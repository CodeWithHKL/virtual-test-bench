# Test plans (`*.vtp`)

`vtb-runner` executes test plans, which are plain-text files listing tests and their steps. Adding a test means editing a plan, not C++ code.

```
plan "Sensor node smoke test"
set response_timeout 500ms

test "Stuck temperature sensor is detected"
    fault temperature stuck
    wait_status temperature STUCK within 3500ms
    expect temperature.detect_ms between 1500 and 3000   # 20 samples at 100 ms
    fault temperature none
    wait_status temperature OK within 1500ms
```

Run it like this.

```bash
build/host/vtb-runner --port 5555 --html report.html plans/smoke.vtp
build/host/vtb-runner --check plans/smoke.vtp      # only check the plan for mistakes
build/host/vtb-runner --list plans/smoke.vtp       # list its tests
```

## Syntax

- Each line holds one command and its arguments. Indentation doesn't matter, but it makes the steps of a test easier to read.
- `#` starts a comment, which runs to the end of the line.
- `"double quotes"` turn several words into one argument. Inside quotes, `\"` stands for a quote and `\\` for a backslash.
- Durations are written as `500`, `500ms`, `500 ms`, `2s` or `1.5 s`. A bare number means milliseconds.
- Numbers can be decimal (`25`, `-1.5`) or hexadecimal (`0x55`).
- Names are case-insensitive, so `OK` and `ok` are the same.

A plan starts with `plan "<name>"`, followed by optional `set` lines and then the tests.

| Setting | Default | Meaning |
|---|---|---|
| `set response_timeout <time>` | `500ms` | how long to wait for each response |
| `set retries <n>` | `2` | extra attempts when a response doesn't arrive (0–10) |

Each test starts with `test "<name>"`. Test names must be unique, and every test needs at least one step.

## Steps

Steps that talk to the device record **measurements**. `expect` checks a measurement against a limit, and `save` stores one in a variable. Measurements belong to a single test. Each test starts with none, so tests can't depend on each other's leftovers.

| Step | What it does | Records |
|---|---|---|
| `ping ["text"]` | sends PING and checks the echo | `ping.rtt_ms` |
| `info` | GET_INFO | `info.protocol_version`, `info.firmware`, `info.sensor_count`, `info.reset_reason`, `info.boot_count`, `info.uptime_ms` |
| `read <sensor>` | READ_SENSOR | `<sensor>.status`, `<sensor>.value`, `<sensor>.samples` |
| `stats` | GET_STATS | `stats.rx_frames`, `stats.rx_crc_errors`, `stats.rx_len_errors`, `stats.rx_timeouts`, `stats.rx_overflows`, `stats.tx_frames`, `stats.nacks`, `stats.sensor_samples`, `stats.stack_free_sensor`, `stats.stack_free_comm`, `stats.stack_free_supervisor` |
| `fault <sensor> <mode> [value]` | injects a sensor fault (see below) | |
| `hang` | makes the sensor task hang (watchdog test) | |
| `crash` | makes the firmware execute an undefined instruction | |
| `reset` | software reset | |
| `stream <period>` / `stream off` | starts (50 ms – 10 s) or stops telemetry | |
| `telemetry <duration>` | collects telemetry for that long | `telemetry.count`, `telemetry.min_gap_ms`, `telemetry.max_gap_ms`, `telemetry.not_ok` |
| `wait <duration>` | pauses | |
| `wait_status <sensor> <STATUS> within <time>` | reads the sensor every 50 ms until it reports STATUS | `<sensor>.status`, `<sensor>.value`, `<sensor>.samples`, `<sensor>.detect_ms` |
| `wait_reboot within <time>` | polls GET_INFO until the boot count changes. Needs an earlier `info` in the same test. | all `info.*`, `reboot.time_ms`, `reboot.missed_polls` |
| `wait_disconnect within <time>` | waits for the device to close the link | `disconnect.time_ms` |
| `send <type> [bytes...]` | sends any request, e.g. `send READ_SENSOR 9` or `send 0x55`. Bytes can be numbers or `"text"`. | `reply.kind` (`RESPONSE`/`NACK`), `reply.nack`, `reply.length` |
| `inject <link fault>` | sends a damaged frame (`crc_error`, `truncated_frame` or `length_error`) | `inject.replies` |
| `expect <measurement> <op> <value>` | limit check (see below) | |
| `save <measurement> as <name>` | stores a number for later `expect` lines | |

The sensors are `temperature` (°C), `humidity` (%RH) and `supply` (V). Measurements and `fault` parameters use these units.

Sensor fault modes

| Mode | Value | Effect |
|---|---|---|
| `none` | | clears the fault |
| `stuck` | | the value freezes |
| `noisy` | noise amplitude, e.g. `1.0` | random noise of ± value |
| `offline` | | the sensor stops responding |
| `forced` | value to report, e.g. `200` | the sensor reports exactly this value |
| `drift` | change per second, e.g. `40` | the value drifts steadily |

| Kind | Names |
|---|---|
| Statuses | `OK`, `NOT_READY`, `OFFLINE`, `OUT_OF_RANGE`, `SPIKE`, `STUCK` |
| Reset reasons | `power_on`, `software`, `watchdog`, `unknown` |
| NACK codes | `UNKNOWN_TYPE`, `BAD_LENGTH`, `BAD_ARGUMENT` |

## Limit checks

```
expect temperature.value between 20 and 30     # inclusive
expect stats.rx_overflows == 0
expect telemetry.max_gap_ms <= 200
expect info.reset_reason == watchdog            # names only support == and !=
save info.boot_count as boots_before
...
expect info.boot_count == boots_before + 1     # saved variable, optional + or - offset
```

The operators are `==`, `!=`, `<`, `<=`, `>`, `>=` and `between <low> and <high>`. Numbers are compared with a tiny tolerance, so a value like `3.3` compares equal even after a round trip through milli-units.

## What counts as pass, fail and error

| Outcome | When | What happens next |
|---|---|---|
| **PASS** | every check passed | |
| **FAIL** | an `expect` failed | the test continues, so the report shows every measurement |
| **FAIL** | a `wait_*` step reached its time limit | the test stops, because its remaining steps assume the wait succeeded |
| **ERROR** | communication broke down (no response after retries, unexpected NACK, link closed) | the test stops |
| **SKIPPED** | the device link was already closed, or `--stop-on-failure` was given | |

After any test that doesn't pass, the runner clears all sensor faults and stops telemetry, so one failure doesn't cause failures in the tests after it.

## Mistakes are caught before anything runs

The whole plan is checked before the runner connects to the device. Each error names the line and, where it can, suggests a fix.

```
smoke.vtp:42: unknown measurement 'stats.crc_errors' (did you mean 'stats.rx_crc_errors'?)
smoke.vtp:17: 'stats.rx_frames' is not measured yet in this test: add a 'stats' step before this line
smoke.vtp:30: 'wait_reboot' needs an 'info' step earlier in the same test, to know the boot count before the reboot
```

CI runs `vtb-runner --check` on every plan in `plans/`.

## Reports

| Option | Format | For |
|---|---|---|
| `--html <file>` | one self-contained page with failed tests expanded | people |
| `--json <file>` | every check, measurement and log line | scripts, dashboards |
| `--junit <file>` | JUnit XML | CI systems such as GitHub Actions, Jenkins and GitLab |

The exit code is `0` when all tests passed, `1` when a test did not pass, `2` for a usage or plan error and `3` when the device can't be reached.
