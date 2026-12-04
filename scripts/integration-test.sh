#!/usr/bin/env bash
# End-to-end test of the real firmware in QEMU, driven by vtb-runner.
#
# 1. Boots the firmware with UART1 on a TCP port.
# 2. Runs the plan and writes JSON, HTML and JUnit reports. The smoke plan
#    ends with a deliberate crash.
# 3. Checks that QEMU exited with the HardFault code (3).
# The UART0 console log is printed at the end and saved with the reports.
#
# Usage: scripts/integration-test.sh <sensor_node.elf> <vtb-runner> <plan.vtp> [report-dir]
set -uo pipefail

ELF="${1:?usage: integration-test.sh <elf> <vtb-runner> <plan.vtp> [report-dir]}"
RUNNER="${2:?missing path to vtb-runner}"
PLAN="${3:?missing path to the test plan}"
REPORT_DIR="${4:-reports}"
PORT="${VTB_PORT:-$((20000 + RANDOM % 20000))}"
HARDFAULT_EXIT=3

if [[ ! -f "$ELF" ]]; then
    echo "FAIL: firmware image $ELF not found: build the firmware first (scripts/build.sh)"
    exit 1
fi

mkdir -p "$REPORT_DIR"
CONSOLE_LOG="$REPORT_DIR/console.log"
: > "$CONSOLE_LOG"

qemu-system-arm \
    -machine mps2-an385 -cpu cortex-m3 \
    -display none -monitor none \
    -serial "file:$CONSOLE_LOG" \
    -serial "tcp:127.0.0.1:$PORT,server=on,wait=off" \
    -semihosting-config enable=on,target=native \
    -kernel "$ELF" &
QEMU_PID=$!

cleanup() {
    kill "$QEMU_PID" 2>/dev/null
    echo
    echo "----- firmware console (UART0), also in $CONSOLE_LOG -----"
    cat "$CONSOLE_LOG"
}
trap cleanup EXIT

"$RUNNER" --port "$PORT" \
    --json "$REPORT_DIR/report.json" \
    --html "$REPORT_DIR/report.html" \
    --junit "$REPORT_DIR/junit.xml" \
    "$PLAN"
RUNNER_RC=$?

# The crash request should have made the HardFault handler stop QEMU.
QEMU_RC=0
for _ in $(seq 50); do
    if ! kill -0 "$QEMU_PID" 2>/dev/null; then
        break
    fi
    sleep 0.1
done
if kill -0 "$QEMU_PID" 2>/dev/null; then
    echo "FAIL: QEMU still running after the test plan"
    QEMU_RC=1
else
    wait "$QEMU_PID"
    EXIT_CODE=$?
    if [[ "$EXIT_CODE" -eq "$HARDFAULT_EXIT" ]]; then
        echo "PASS: QEMU exited with the HardFault code ($EXIT_CODE)"
    else
        echo "FAIL: QEMU exit code $EXIT_CODE, expected $HARDFAULT_EXIT"
        QEMU_RC=1
    fi
fi

if [[ "$RUNNER_RC" -ne 0 || "$QEMU_RC" -ne 0 ]]; then
    exit 1
fi
exit 0
