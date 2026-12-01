import time

import pytest

from ecu import Ecu, NegativeResponse


@pytest.fixture(scope="session")
def ecu():
    e = Ecu()
    yield e
    e.close()


def reset_faults(ecu):
    """Stop fault injection and clear DTCs (retry while the fault is still active)."""
    ecu.inject_rollover(False)
    deadline = time.time() + 2.0
    while True:
        try:
            ecu.clear_dtcs()
            return
        except NegativeResponse as e:
            if e.nrc != 0x22 or time.time() > deadline:
                raise
            time.sleep(0.1)


@pytest.fixture(autouse=True)
def clean_state(ecu):
    """Every test starts and ends with no injected fault and no stored DTC."""
    reset_faults(ecu)
    yield
    reset_faults(ecu)
