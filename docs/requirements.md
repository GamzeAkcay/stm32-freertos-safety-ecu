# Requirements & Verification

**System:** FreeRTOS safety ECU on STM32F407, started and updated by the [STM32 UDS bootloader](https://github.com/GamzeAkcay/stm32-uds-bootloader). Monitors rollover with the on-board LIS3DSH accelerometer, latches a safe state on faults, supervises its tasks with the independent watchdog, and offers UDS diagnostics over CAN.

Verification methods: **M** = measurement (logic analyzer), **H** = automated HIL test (Python on the Raspberry Pi tester, see [hil-results.txt](hil-results.txt)), **U** = unit test (host), **R** = review / inspection.
Status: **Pass** = verified with the result shown, **TBD** = not yet verified, **Deferred** = moved to a later stage.

## 1. Boot and update

| ID | Requirement | Method | Result |
|---|---|---|---|
| REQ-B01 | The application runs correctly when started by the bootloader from `0x08008000` (vector table relocated, FreeRTOS scheduler starts) | H | **Pass**: every HIL test runs on the application started by the bootloader |
| REQ-B02 | `0x22 F189` returns the application software version | H | **Pass**: `v1.4` |
| REQ-B03 | On `0x10 02` the application hands control to the bootloader, which stays in programming mode; a new image can then be written and started over CAN without touching the board | H | **Pass**: 7.6 s, no button pressed |
| REQ-B04 | If the application does not confirm a healthy boot in 3 consecutive starts, the bootloader stops jumping to it and waits in programming mode | H | **Pass**: crashing image started exactly 3 times, then the bootloader answered 40/40 probes; recovered over CAN in 8.4 s |
| REQ-B05 | The application confirms a healthy boot after running for 5 s with all tasks alive | H | **Pass**: boot counter 1 right after start, 0 after 5.5 s |

## 2. Timing

| ID | Requirement | Method | Result |
|---|---|---|---|
| REQ-T01 | The accelerometer is sampled every 10 ms, jitter ≤ 50 µs (measured at a GPIO toggled by the sampling task) | M | TBD |
| REQ-T02 | A heartbeat frame is sent on CAN every 100 ms ± 1 ms | H | **Pass**: mean 99.99 ms, worst deviation 0.03 ms (tester clock). Before switching the PLL source from HSI to HSE: mean 99.76 ms |
| REQ-T03 | After a fault is confirmed, the safe-state output is set within 5 ms | M | TBD |
| REQ-T04 | The application answers UDS requests within 50 ms (P2 server time) | H | **Pass**: 0.6 ms |
| REQ-T05 | After `0x10 02`, the bootloader is ready to accept a download within 500 ms | H | TBD (the update works with a 500 ms wait; not measured separately) |

## 3. Fault handling

| ID | Requirement | Method | Result |
|---|---|---|---|
| REQ-F01 | Tilt above ~45° continuously for 500 ms raises a rollover DTC and enters the safe state; shorter tilts are ignored | H | **Pass**: fault reported on CAN 515–567 ms after injection; a 300 ms tilt raises no DTC |
| REQ-F02 | Acceleration magnitude above a shock threshold raises a shock DTC | U, H | Deferred |
| REQ-F03 | The safe state is latched; it is cleared only by `0x14` and only if no fault condition is still present | H | **Pass**: clear while active → NRC `0x22`; stored → cleared |
| REQ-F04 | Stored DTCs can be read with `0x19` | H | **Pass**: `0x900100` status `0x09` active, `0x08` stored |
| REQ-F05 | If any monitored task misses its liveness check-in, the independent watchdog resets the MCU within 1.2 s (200 ms supervisor window + watchdog timeout, 500 ms nominal, up to ~940 ms with the LSI tolerance); the reset cause can be read over UDS after reboot | H | **Pass**: last heartbeat 438–464 ms after the task hung; reset cause `0x02` (watchdog) |
| REQ-F06 | Test builds offer fault-injection routines (`0x31`) that simulate faults without touching the hardware | R, H | **Pass**: `F001` rollover, `F002` hung task |

## 4. Robustness

| ID | Requirement | Method | Result |
|---|---|---|---|
| REQ-R01 | Every task keeps ≥ 25 % unused stack (stack high-water mark) under worst-case test load | M | TBD |
| REQ-R02 | No heap allocation after the scheduler has started | R | **Pass**: all queues, mutexes, event groups and tasks are created in `app_main` before the scheduler starts |
| REQ-R03 | Stack overflow and malloc failure are trapped by hooks and indicated (red LED) | R | **Pass**: hooks implemented |
| REQ-R04 | Data shared between tasks is accessed only through queues, task notifications, an event group, a mutex or atomics | R | **Pass** |
| REQ-R05 | Application code is C++ without exceptions or RTTI; all objects are statically allocated | R | **Pass**: `-fno-exceptions -fno-rtti`, no `new` |

## 5. CAN interface (500 kbit/s, standard IDs)

| ID | Direction | Content |
|---|---|---|
| 0x7E0 | tester → ECU | UDS requests (ISO-TP), same IDs as the bootloader |
| 0x7E8 | ECU → tester | UDS responses (ISO-TP) |
| 0x100 | ECU → tester | Heartbeat: state, uptime (ms) |

### UDS services in the application

| Service | Use |
|---|---|
| `0x10 02` | Enter programming session → hand over to the bootloader |
| `0x14` | Clear DTCs (only if the fault condition is gone) |
| `0x19 02` | Read DTCs |
| `0x22` | Read data: `F189` software version, `FD00` last reset cause (1 power-on, 2 watchdog, 3 software, 4 reset pin), `FD01` unconfirmed boots |
| `0x31` | Routine control (fault injection): `F001` rollover, `F002` hung task |

## 6. Decisions made during the project

- **Where the bootloader marker and boot counter live:** CCM RAM at `0x10000000`. Neither image uses it, it is not cleared by a reset, and a magic word detects the random content after power-on.
- **Watchdog timeout:** ~500 ms nominal (LSI, prescaler 32, reload 499), long enough for the slowest task loop (100 ms heartbeat) with margin, short enough to stop a hung system within about half a second.
- **Clock source:** the PLL runs from the 8 MHz crystal (HSE). The first HIL heartbeat measurement showed the internal oscillator (HSI) running 0.24 % fast.
