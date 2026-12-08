# Virtual Test Bench

[![CI](https://github.com/CodeWithHKL/virtual-test-bench/actions/workflows/ci.yml/badge.svg)](https://github.com/CodeWithHKL/virtual-test-bench/actions/workflows/ci.yml)

![C](https://img.shields.io/badge/C11-A8B9CC?logo=c&logoColor=black)
![C++20](https://img.shields.io/badge/C%2B%2B20-00599C?logo=cplusplus&logoColor=white)
![ARM Cortex-M3](https://img.shields.io/badge/ARM_Cortex--M3-0091BD?logo=arm&logoColor=white)
![FreeRTOS](https://img.shields.io/badge/FreeRTOS-V11.3-2E7D32)
![QEMU](https://img.shields.io/badge/QEMU-mps2--an385-FF6600?logo=qemu&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-064F8C?logo=cmake&logoColor=white)
![GoogleTest](https://img.shields.io/badge/GoogleTest-4285F4?logo=google&logoColor=white)
![Python](https://img.shields.io/badge/Python-3776AB?logo=python&logoColor=white)
![GitHub Actions](https://img.shields.io/badge/GitHub_Actions-2088FF?logo=githubactions&logoColor=white)
![Linux](https://img.shields.io/badge/Linux%20%2F%20WSL-FCC624?logo=linux&logoColor=black)

FreeRTOS firmware for an ARM Cortex-M3 sensor node running on an emulated board (QEMU), plus a C++20 test runner that tests it over a binary protocol. It covers fault injection, limit checks, watchdog recovery and crash handling, and writes HTML, JSON and JUnit reports. No hardware is needed. Every commit builds the firmware, boots it in the emulator and runs the full test plan in CI.

```
┌───────────────────────────────────┐                     ┌──────────────────────────────────┐
│ Sensor node firmware (C, FreeRTOS) │  UART1 over TCP     │ vtb-runner (C++20)               │
│ on QEMU mps2-an385 (Cortex-M3)     │ ◄─────────────────► │  plans/smoke.vtp ─► 20 tests     │
│                                    │  binary protocol    │  limit checks, fault injection   │
│  supervisor ─ feeds watchdog       │  with CRC-16        │  ─► report.html / .json / junit  │
│  sensor     ─ sample + diagnose    │                     └──────────────────────────────────┘
│  comm       ─ protocol, telemetry  │  UART0 ──► human-readable log
└───────────────────────────────────┘
      the same C protocol code is compiled into both sides
```

## Roadmap

| Phase | Status | Contents |
|---|---|---|
| 1. Bare metal | ✅ | Startup code, linker script, vector table, UART driver, SysTick, HardFault reporting, boot self-test in CI |
| 2. FreeRTOS sensor node | ✅ | Three tasks, mutex/event group/stream buffer, interrupt-driven UART, binary protocol + CRC, simulated sensors with fault injection, plausibility diagnostics, hardware watchdog, reset-reason tracking, integration test |
| 3. C++ test runner | ✅ | C++20 runner sharing the firmware's C protocol code, receive thread + thread-safe queue, retries, test-plan language with limit checks, HTML/JSON/JUnit reports, 93 GoogleTest unit tests under ASan/UBSan/TSan |

## Build and run

Needs Linux or WSL (Ubuntu 24.04).

```bash
sudo apt install build-essential cmake ninja-build gcc-arm-none-eabi qemu-system-arm gdb-multiarch python3

scripts/build.sh          # firmware, PC tools, all tests, and the smoke plan against the firmware in QEMU
scripts/build.sh --tsan   # also run the PC unit tests under ThreadSanitizer
```

The integration test boots the firmware in QEMU and runs [`plans/smoke.vtp`](plans/smoke.vtp) against it.

```
[==========] 20 test(s) from plan "Sensor node smoke test", device 127.0.0.1:30520 running firmware 0.2.1
[ RUN      ] Ping echoes its payload
[       OK ] Ping echoes its payload (46 ms)
...
[ RUN      ] Stuck temperature sensor is detected
[       OK ] Stuck temperature sensor is detected (2059 ms)
...
[ RUN      ] Hung task: the watchdog resets the chip
[       OK ] Hung task: the watchdog resets the chip (1136 ms)
...
[==========] 20 test(s) ran in 10.17 s
[  PASSED  ] 20 test(s)
PASS: QEMU exited with the HardFault code (3)
```

Reports go to `build/host/reports/`. `report.html` is for people, `report.json` for scripts and `junit.xml` for CI.

### Write your own test plan

```
plan "My checks"

test "Forced 200 °C reading is flagged OUT_OF_RANGE"
    fault temperature forced 200
    wait_status temperature OUT_OF_RANGE within 1s
    expect temperature.value == 200
    fault temperature none
```

The language is described in [docs/test-plans.md](docs/test-plans.md). Mistakes are reported with their line number before anything runs.

```
$ build/host/vtb-runner plans/mine.vtp
mine.vtp:4: unknown measurement 'stats.crc_errors' (did you mean 'stats.rx_crc_errors'?)
```

### Play with the sensor node

In one terminal, run the firmware with its log in the terminal and its data link on TCP port 5555.
```bash
QEMU_TIMEOUT=0 QEMU_LINK=tcp:127.0.0.1:5555,server=on,wait=off \
    scripts/run-qemu.sh build/firmware/sensor_node.elf
```

In a second terminal, run a plan against it or talk to it by hand.
```bash
build/host/vtb-runner --port 5555 --html report.html plans/smoke.vtp
build/host/vtb-runner --port 5555 --filter "Stuck" --trace plans/smoke.vtp   # one test, every frame printed

tools/vtb_probe.py info                  # firmware version, boot count, last reset reason
tools/vtb_probe.py read                  # all sensors with their diagnostic status
tools/vtb_probe.py stream 200            # live telemetry, 5 per second
tools/vtb_probe.py fault 0 stuck         # freeze the temperature sensor, which turns STUCK after 2 s
tools/vtb_probe.py fault 0 none          # clear the fault
tools/vtb_probe.py hang                  # hang a task and let the watchdog reboot the chip
tools/vtb_probe.py stats                 # link error counters, minimum free stack per task
```

### Debugging with GDB

```bash
QEMU_EXTRA="-s -S" QEMU_TIMEOUT=0 scripts/run-qemu.sh build/firmware/sensor_node.elf   # waits for gdb on :1234
gdb-multiarch build/firmware/sensor_node.elf -ex "target remote :1234" -ex "break main" -ex "continue"
```

## Project layout

```
firmware/
  bsp/                      board support, shared by every image
    linker/mps2_an385.ld      memory map with flash, RAM and .noinit
    src/startup.c             vector table + Reset_Handler
    src/uart.c                CMSDK UART driver (two instances)
    src/watchdog.c            CMSDK watchdog driver + NMI handler
    src/reset.c               software reset, reset reason kept across reboots
    src/fault.c               HardFault handler that decodes the cause and prints the crash PC
  lib/                      portable C with no hardware access, also built into the PC tools
    protocol/                 frame encoder, CRC-16, byte-by-byte parser
    sensing/                  simulated sensors with faults, plausibility diagnostics
  apps/
    selftest/                 bare-metal boot self-test
    sensor_node/              FreeRTOS application
  third_party/FreeRTOS-Kernel/  V11.3.3, vendored unmodified (MIT)
host/                       PC tools, C++20
  src/vtb/
    frame.*                   C++ types around the shared C encoder/parser
    thread_safe_queue.hpp     bounded queue between the receive thread and the runner
    tcp_link.*                socket + receive thread (std::jthread), inter-byte timeout
    device_client.*           request/response matching by SEQ, retries, telemetry routing
    messages.*                typed payload decoding, names for codes
    plan.hpp, plan_parser.cpp test-plan language as a std::variant of step types
    runner.*                  executes steps with std::visit, limit checks, cleanup
    report_*.cpp              HTML, JSON and JUnit XML reports
  app/main.cpp                vtb-runner command line
  tests/                      GoogleTest unit tests + FakeDevice (in-process firmware stand-in)
plans/smoke.vtp             the test plan run in CI
tools/vtb_probe.py          protocol CLI for manual poking (Python, standard library only)
scripts/                    build, QEMU runner, integration test, CI summary
docs/                       protocol and test-plan language references
```

## Design notes

### The C++ test runner

**One protocol implementation, two sides.** The PC tools compile `firmware/lib/protocol` and `firmware/lib/sensing`, the same C files that run on the chip. The runner and the firmware can't disagree about framing or CRC, and the firmware's diagnostics are unit-tested on the PC without QEMU.

**Threads.** A receive thread (`std::jthread`) reads the socket, feeds the parser and puts responses and telemetry in separate queues. The test thread sends a request and waits on the response queue with a timeout. `ThreadSafeQueue` uses a mutex and a condition variable, so the waiting thread sleeps instead of polling. It is bounded, and when nobody reads telemetry the oldest frames are dropped and counted. `DeviceClient` declares the link last, so the receive thread stops before the queues it writes to are destroyed.

**Requests, retries and stale answers.** Each request gets a new SEQ number and retries reuse it, so an answer to any attempt is accepted. A late answer to an earlier request is counted and ignored. If the device closes the link, as QEMU does after the crash test, waiting threads wake at once instead of timing out.

**Test plans as data.** Each step type is a struct. A test is a `std::vector` of `std::variant<Ping, Info, ..., Expect>`, run step by step with `std::visit`. Before anything runs, the parser checks that every `expect` uses a measurement an earlier step of the same test produces. At runtime the runner checks that each step really recorded what it promised, so the two can't drift apart.

**Pass, fail, error.** A failed `expect` marks the test FAIL but lets it continue, so every measurement still ends up in the report. A failed `wait_*` stops the test, because the steps after it depend on it. A communication problem is an ERROR, kept separate from a failed limit. After any test that doesn't pass, the runner clears all faults so the failure doesn't spill into the next test.

**Testing the tester.** `tests/fake_device.cpp` is an in-process TCP server that speaks the protocol and misbehaves on request. It can drop requests, answer late, send a stale SEQ first, send responses one byte at a time or disconnect. That covers the client's retry and matching logic and the runner's verdicts without QEMU. The unit tests run under AddressSanitizer and UndefinedBehaviorSanitizer by default, and under ThreadSanitizer with `--tsan`.

### Tasks and how they share data

| Task | Priority | Runs | Job |
|---|---|---|---|
| supervisor | 4 (highest) | at most every 300 ms | feeds the watchdog only if every task checked in |
| sensor | 3 | every 100 ms (`xTaskDelayUntil`, no drift) | samples, runs diagnostics, updates the readings table |
| comm | 2 | when bytes arrive / telemetry is due | parses frames, answers requests, streams telemetry |

- The **readings table** is protected by a **mutex**. The sensor task writes it and the comm task reads it. The lock is held only while copying, never while logging.
- The UART **interrupt** only moves bytes into a **stream buffer**. The comm task blocks on that buffer until data arrives.
- For **health check-ins**, each task sets its bit in an **event group** and the supervisor waits for all of them.
- **Logging** takes a mutex so lines from two tasks don't mix. It uses a small formatter instead of newlib's `printf`, which is large and may use the heap.
- Everything is **statically allocated**. With no heap, memory use is fixed at link time and can't run out or fragment.

### Why a supervisor task feeds the watchdog
A timer interrupt would keep feeding the watchdog even if every task had hung. Instead, the supervisor feeds it only when **all** monitored tasks have checked in. In the integration test, `HANG_TASK` puts the sensor task into an endless loop, which also starves the lower-priority comm task. The supervisor sees the missing check-in and stops feeding. The watchdog raises an NMI, where the reason is recorded, and resets the chip 500 ms later. After the reboot, `GET_INFO` reports the watchdog as the reset reason and a higher boot count.

### Surviving a reset with `.noinit`
The reset reason lives in a RAM section that `Reset_Handler` neither copies nor zeroes. RAM keeps its contents through a reset but not through a power cycle. A magic number and a check value tell a real record apart from the random contents of RAM at power-up.

### Sensor diagnostics
Each sample is checked for **range** (200 °C is impossible), **rate of change** (5 °C in 100 ms is not plausible) and a **stuck value** (20 identical samples, since real signals always have some noise). The tests inject each failure and check that the firmware classifies it correctly.

### Protocol robustness
The protocol has a start-of-frame byte for resynchronisation, a length check, CRC-16 on every frame, a 50 ms inter-byte timeout for truncated frames and an error counter for each failure type. The integration test sends corrupted and truncated frames on purpose and checks the counters. See [docs/protocol.md](docs/protocol.md).

### How the chip boots
1. On **reset**, the Cortex-M3 loads the stack pointer from address `0x0` and jumps to the address at `0x4` (`Reset_Handler`). Both come from the vector table in `startup.c`.
2. **`.data`** initial values are copied from flash to RAM.
3. **`.bss`** is zeroed.
4. **`main()`** is called.

The `selftest` image checks each step. The `selftest_fault` image crashes on purpose to check that the HardFault handler reports the cause (`CFSR`), the crash address (`PC`) and which stack was in use (MSP or PSP).

### How tests pass or fail
Self-test images end with a **semihosting** exit call (`bkpt 0xAB`), and QEMU exits with the firmware's return code. The sensor node runs forever, so its integration test drives it over TCP with `vtb-runner` and finally sends `CRASH`, then checks that QEMU exits with the HardFault code `3`. Timeouts catch hangs.

## References
- ARMv7-M Architecture Reference Manual (exception model, SCB, NVIC, SysTick)
- ARM AN385, Cortex-M3 SMM on V2M-MPS2 (memory map, IRQ numbers)
- ARM CoreLink CMSDK Technical Reference Manual (APB UART, APB watchdog)
- FreeRTOS reference manual and the "Mastering the FreeRTOS Real Time Kernel" guide
- ARM Semihosting Specification
