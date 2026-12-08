"""HIL test suite for the FreeRTOS safety ECU.

Run on the Raspberry Pi:  python3 -m pytest -v -s
Each test names the requirement it verifies (docs/requirements.md).
"""
import statistics
import subprocess
import time
from pathlib import Path

import pytest

from ecu import NegativeResponse

DTC_ROLLOVER = 0x900100


def test_version_is_reported(ecu):
    """REQ-B02, REQ-T04: 0x22 F189 returns the software version within 50 ms."""
    r, elapsed = ecu.request(bytes([0x22, 0xF1, 0x89]))
    version = r[3:].decode("ascii")
    print(f"\n    version {version}, response time {elapsed * 1000:.1f} ms")
    assert r[:3] == bytes([0x62, 0xF1, 0x89])
    assert version.startswith("v")
    assert elapsed < 0.050


def test_unknown_data_identifier_is_rejected(ecu):
    """Unsupported DID -> NRC 0x31 (requestOutOfRange)."""
    with pytest.raises(NegativeResponse) as e:
        ecu.request(bytes([0x22, 0xF1, 0x90]))
    assert e.value.nrc == 0x31


def test_heartbeat_period(ecu):
    """REQ-T02: heartbeat every 100 ms."""
    hb = ecu.heartbeats(3.0)
    assert len(hb) >= 28, f"only {len(hb)} heartbeats in 3 s"
    ecu_periods = [b.uptime_ms - a.uptime_ms for a, b in zip(hb, hb[1:])]
    rx_periods = [(b.rx_time - a.rx_time) * 1000 for a, b in zip(hb, hb[1:])]
    print(f"\n    {len(hb)} frames | ECU clock: {min(ecu_periods)}..{max(ecu_periods)} ms"
          f" | tester clock: mean {statistics.mean(rx_periods):.2f} ms,"
          f" worst deviation {max(abs(p - 100) for p in rx_periods):.2f} ms")
    assert all(99 <= p <= 101 for p in ecu_periods)
    assert abs(statistics.mean(rx_periods) - 100) < 1.0


def test_rollover_dtc_lifecycle(ecu):
    """REQ-F01, F03, F04, F06: active -> cannot clear -> stored -> cleared."""
    assert DTC_ROLLOVER not in ecu.read_dtcs()

    ecu.inject_rollover(True)
    time.sleep(0.7)                                       # longer than the 500 ms debounce
    assert ecu.read_dtcs().get(DTC_ROLLOVER) == 0x09      # testFailed + confirmed

    with pytest.raises(NegativeResponse) as e:
        ecu.clear_dtcs()
    assert e.value.nrc == 0x22                            # conditionsNotCorrect while active

    ecu.inject_rollover(False)
    time.sleep(0.05)
    assert ecu.read_dtcs().get(DTC_ROLLOVER) == 0x08      # stored, waiting to be cleared

    ecu.clear_dtcs()
    assert DTC_ROLLOVER not in ecu.read_dtcs()


def test_short_tilt_is_debounced(ecu):
    """REQ-F01: a tilt shorter than 500 ms must not raise a fault."""
    ecu.inject_rollover(True)
    time.sleep(0.3)
    ecu.inject_rollover(False)
    time.sleep(0.05)
    assert DTC_ROLLOVER not in ecu.read_dtcs()


def test_fault_reaction_time(ecu):
    """REQ-F01: from fault injection to the heartbeat reporting the fault."""
    ecu.inject_rollover(True)
    t = ecu.wait_heartbeat_state(1, timeout=2.0)
    print(f"\n    injection -> fault reported on CAN: {t * 1000:.0f} ms"
          f" (500 ms debounce + up to 100 ms heartbeat period)")
    assert 0.45 < t < 0.70


def test_update_over_can_without_touching_the_board(ecu):
    """REQ-B03: running application -> bootloader -> new image -> application, over CAN only."""
    before = ecu.read_version()
    client = Path.home() / "update_client.py"
    image = Path.home() / "safety_ecu.bin"
    t0 = time.time()
    res = subprocess.run(["python3", str(client), str(image)],
                         capture_output=True, text=True, timeout=90)
    print("\n" + "\n".join("    " + line for line in res.stdout.splitlines()[-3:]))
    assert res.returncode == 0, res.stdout + res.stderr
    assert ecu.read_version() == before                   # same image re-flashed
    print(f"    full cycle: {time.time() - t0:.1f} s")


# ---------------------------------------------------------------------------
# Watchdog and boot confirmation
# ---------------------------------------------------------------------------
RESET_CAUSE_WATCHDOG = 0x02
BOOT_CONFIRM_TIME = 5.0          # s of healthy operation before the app confirms its boot


def test_watchdog_resets_a_hung_task(ecu):
    """REQ-F05, REQ-B05: a hung task -> watchdog reset -> application restarts,
    knows why it was reset, and confirms the boot after 5 s of healthy operation."""
    ecu.wait_boot_confirmed()            # previous test may have just restarted the ECU
    t_inject = ecu.inject_hang()
    t_last = ecu.last_heartbeat_before_silence()
    reset_time = t_last - t_inject

    t_back = ecu.wait_for_app(timeout=10.0)
    cause = ecu.reset_cause()
    count_after_start = ecu.boot_count()
    print(f"\n    task hung -> last heartbeat: {reset_time * 1000:.0f} ms"
          f" | back online after {t_back:.1f} s (incl. 2 s bootloader window)"
          f" | reset cause 0x{cause:02X} | boot count {count_after_start}")

    assert reset_time < 1.2              # 200 ms supervisor window + IWDG (LSI tolerance)
    assert cause == RESET_CAUSE_WATCHDOG
    assert count_after_start == 1        # started, not yet confirmed

    time.sleep(BOOT_CONFIRM_TIME + 0.5)
    assert ecu.boot_count() == 0         # confirmed healthy


# ---------------------------------------------------------------------------
# Crashing image: the bootloader must give up after 3 unconfirmed boots
# ---------------------------------------------------------------------------
BROKEN_IMAGE = Path(__file__).parent / "broken_image.bin"


@pytest.mark.skipif(not BROKEN_IMAGE.exists(), reason="hil/broken_image.bin not built")
def test_bootloader_stops_starting_a_crashing_image(ecu):
    """REQ-B04: an image that hangs at start-up is started exactly 3 times;
    then the bootloader stays and the board is recovered over CAN."""
    client = Path.home() / "update_client.py"
    good = Path.home() / "safety_ecu.bin"
    good_version = ecu.read_version()

    # 1. Flash the crashing image (its CRC is valid, so the bootloader will start it).
    #    Stop the client as soon as it has sent the reset: from here on we watch the bus.
    proc = subprocess.Popen(["python3", "-u", str(client), str(BROKEN_IMAGE)],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    out = []
    for line in proc.stdout:
        out.append(line)
        if line.startswith("reset sent"):
            break
    proc.kill()
    proc.wait()
    assert out and out[-1].startswith("reset sent"), "".join(out)

    # 2. Watch who answers for 14 s. Expected: bootloader window (2 s) -> silence
    #    (the image hangs until the watchdog resets it), three times; then only
    #    the bootloader, because 3 starts were never confirmed.
    timeline = []
    t0 = time.time()
    while time.time() - t0 < 14.0:
        timeline.append((time.time() - t0, ecu.probe()))
        time.sleep(0.1)

    starts, prev = [], None
    for t, who in timeline:
        if who is None and prev == "bootloader":
            starts.append(t)                  # bootloader went silent: it started the image
        prev = who
    steady = [who for t, who in timeline if t > timeline[-1][0] - 4.0]
    print("\n    crashing image started at " + ", ".join(f"{t:.1f} s" for t in starts)
          + f" | last 4 s: {steady.count('bootloader')}/{len(steady)} probes answered"
          f" by the bootloader, {steady.count('app')} by an application")
    assert "app" not in [who for _, who in timeline]
    assert len(starts) == 3
    assert all(who == "bootloader" for who in steady)

    # 3. Recover over CAN with the good image.
    t1 = time.time()
    res = subprocess.run(["python3", str(client), str(good)],
                         capture_output=True, text=True, timeout=120)
    assert res.returncode == 0, res.stdout + res.stderr
    assert ecu.read_version() == good_version
    print(f"    recovered with {good_version} over CAN in {time.time() - t1:.1f} s")
