"""Tester side of the safety ECU: UDS over single-frame ISO-TP and heartbeat capture.

Runs on the Raspberry Pi (SocketCAN, MCP2515). Used by the HIL test suite.
"""
import time
from collections import namedtuple

import can

REQ_ID, RESP_ID, HEARTBEAT_ID = 0x7E0, 0x7E8, 0x100

Heartbeat = namedtuple("Heartbeat", "rx_time state uptime_ms")


class NegativeResponse(Exception):
    def __init__(self, service, nrc):
        super().__init__(f"negative response: service 0x{service:02X}, NRC 0x{nrc:02X}")
        self.service = service
        self.nrc = nrc


class Ecu:
    def __init__(self, channel="can0"):
        self.bus = can.interface.Bus(channel=channel, interface="socketcan")

    def close(self):
        self.bus.shutdown()

    def _flush(self):
        while self.bus.recv(0) is not None:
            pass

    # ------------------------------------------------------------------ UDS
    def request(self, payload, timeout=0.5):
        """Send a single-frame UDS request. Returns (response, elapsed_seconds)."""
        assert len(payload) <= 7
        self._flush()
        t0 = time.perf_counter()
        self.bus.send(can.Message(arbitration_id=REQ_ID,
                                  data=bytes([len(payload)]) + payload,
                                  is_extended_id=False))
        while time.perf_counter() - t0 < timeout:
            m = self.bus.recv(0.01)
            if m is None or m.arbitration_id != RESP_ID:
                continue
            elapsed = time.perf_counter() - t0
            d = bytes(m.data)
            r = d[1:1 + (d[0] & 0x0F)]
            if r[0] == 0x7F:
                raise NegativeResponse(r[1], r[2])
            return r, elapsed
        raise TimeoutError(f"no response to {payload.hex()}")

    def read_version(self):
        r, _ = self.request(bytes([0x22, 0xF1, 0x89]))
        assert r[:3] == bytes([0x62, 0xF1, 0x89]), r.hex()
        return r[3:].decode("ascii")

    def read_dtcs(self, mask=0x09):
        """Stored DTCs as {code: status}."""
        r, _ = self.request(bytes([0x19, 0x02, mask]))
        assert r[:2] == bytes([0x59, 0x02]), r.hex()
        body = r[3:]
        return {int.from_bytes(body[i:i + 3], "big"): body[i + 3]
                for i in range(0, len(body), 4)}

    def clear_dtcs(self):
        r, _ = self.request(bytes([0x14, 0xFF, 0xFF, 0xFF]))
        assert r == bytes([0x54]), r.hex()

    def read_did(self, did):
        """Data bytes of a data identifier (UDS 0x22)."""
        r, _ = self.request(bytes([0x22, did >> 8, did & 0xFF]))
        assert r[:3] == bytes([0x62, did >> 8, did & 0xFF]), r.hex()
        return r[3:]

    def reset_cause(self):
        """DID FD00: 1 power-on, 2 watchdog, 3 software, 4 reset pin, 0 unknown."""
        return self.read_did(0xFD00)[0]

    def boot_count(self):
        """DID FD01: starts the bootloader made without the application confirming it is healthy."""
        return self.read_did(0xFD01)[0]

    def inject_hang(self):
        """Fault injection (UDS 0x31, routine F002): the tilt task stops running.
        The application answers, then stops feeding the watchdog."""
        r, _ = self.request(bytes([0x31, 0x01, 0xF0, 0x02]))
        assert r == bytes([0x71, 0x01, 0xF0, 0x02]), r.hex()
        return time.time()

    def wait_for_app(self, timeout):
        """Seconds until the application answers 0x22 F189 again."""
        t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                self.read_version()
                return time.time() - t0
            except (TimeoutError, NegativeResponse):   # rebooting, or the bootloader answered
                time.sleep(0.1)
        raise TimeoutError(f"application did not answer within {timeout} s")

    def probe(self, timeout=0.3):
        """Who answers right now? 'app', 'bootloader' or None.

        Sends 0x31 02 F001 (stop rollover injection): harmless for both.
        The application accepts it; the bootloader only knows its own routine
        (FF01) and rejects it with a negative response."""
        try:
            self.request(bytes([0x31, 0x02, 0xF0, 0x01]), timeout=timeout)
            return "app"
        except NegativeResponse:
            return "bootloader"
        except TimeoutError:
            return None

    def wait_boot_confirmed(self, timeout=7.0):
        """Wait until the application has confirmed its boot (boot count 0)."""
        end = time.time() + timeout
        while time.time() < end:
            if self.boot_count() == 0:
                return
            time.sleep(0.2)
        raise TimeoutError("boot was not confirmed")

    def inject_rollover(self, on):
        """Fault injection (UDS 0x31, routine F001): simulate a tilted board."""
        sub = 0x01 if on else 0x02
        r, _ = self.request(bytes([0x31, sub, 0xF0, 0x01]))
        assert r == bytes([0x71, sub, 0xF0, 0x01]), r.hex()

    # ------------------------------------------------------------ heartbeat
    def heartbeats(self, duration):
        """Collect heartbeat frames (0x100) for `duration` seconds."""
        self._flush()
        out = []
        end = time.perf_counter() + duration
        while time.perf_counter() < end:
            m = self.bus.recv(0.05)
            if m is not None and m.arbitration_id == HEARTBEAT_ID and m.dlc == 5:
                out.append(Heartbeat(m.timestamp, m.data[0],
                                     int.from_bytes(m.data[1:5], "big")))
        return out

    def last_heartbeat_before_silence(self, silence=0.3, timeout=3.0):
        """Receive time (time.time()) of the last heartbeat before the ECU goes
        silent for `silence` seconds, e.g. because the watchdog reset it."""
        last = None
        end = time.time() + timeout
        while time.time() < end:
            m = self.bus.recv(0.02)
            if m is not None and m.arbitration_id == HEARTBEAT_ID and m.dlc == 5:
                last = m.timestamp
            elif last is not None and time.time() - last > silence:
                return last
        raise TimeoutError(f"heartbeats did not stop within {timeout} s")

    def wait_heartbeat_state(self, state, timeout):
        """Seconds until a heartbeat reports `state`."""
        t0 = time.perf_counter()
        while time.perf_counter() - t0 < timeout:
            m = self.bus.recv(0.05)
            if (m is not None and m.arbitration_id == HEARTBEAT_ID
                    and m.dlc == 5 and m.data[0] == state):
                return time.perf_counter() - t0
        raise TimeoutError(f"no heartbeat with state {state} within {timeout} s")
