#!/usr/bin/env bash
# Boot a firmware image in QEMU (ARM MPS2 AN385, Cortex-M3).
#
# UART0 goes to this terminal and UART1 to QEMU_LINK. The self-test images
# exit through semihosting, and their exit code becomes this script's.
#
# Usage:  scripts/run-qemu.sh [path/to/image.elf]
# Env:    QEMU_TIMEOUT  seconds before QEMU is killed (default 10, 0 = never)
#         QEMU_LINK     where UART1 goes (default "null"), for example
#                         QEMU_LINK=tcp:127.0.0.1:5555,server=on,wait=off
#         QEMU_EXTRA    extra QEMU arguments, e.g. "-s -S" to wait for gdb
#
# Run the sensor node until Ctrl+C with the link on TCP port 5555
#   QEMU_TIMEOUT=0 QEMU_LINK=tcp:127.0.0.1:5555,server=on,wait=off \
#       scripts/run-qemu.sh build/firmware/sensor_node.elf
set -euo pipefail

ELF="${1:-build/firmware/selftest.elf}"
TIMEOUT="${QEMU_TIMEOUT:-10}"
LINK="${QEMU_LINK:-null}"

if [[ ! -f "$ELF" ]]; then
    echo "run-qemu: firmware image not found: $ELF (build it first: scripts/build.sh)" >&2
    exit 2
fi

QEMU_CMD=(
    qemu-system-arm
        -machine mps2-an385
        -cpu cortex-m3
        -display none
        -monitor none
        -serial stdio
        -serial "$LINK"
        -semihosting-config enable=on,target=native
        -kernel "$ELF"
)

# shellcheck disable=SC2206  # QEMU_EXTRA is meant to split into several arguments
QEMU_CMD+=(${QEMU_EXTRA:-})

if [[ "$TIMEOUT" == "0" ]]; then
    exec "${QEMU_CMD[@]}"
else
    exec timeout --foreground "$TIMEOUT" "${QEMU_CMD[@]}"
fi
