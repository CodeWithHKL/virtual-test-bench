#!/usr/bin/env bash
# Build and test the firmware and PC tools, then run the firmware in QEMU
# against the PC tools.
#
#   scripts/build.sh            firmware + PC tools (ASan/UBSan) + integration test
#   scripts/build.sh --tsan     also run the PC unit tests under ThreadSanitizer
#
# Run from anywhere inside Linux/WSL.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUN_TSAN=0
for arg in "$@"; do
    case "$arg" in
        --tsan) RUN_TSAN=1 ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

step() { printf '\n==== %s ====\n' "$1"; }

step "Firmware: build and boot tests"
cd "$ROOT/firmware"
cmake --preset firmware
cmake --build --preset firmware
ctest --preset firmware

step "PC tools: build (AddressSanitizer + UndefinedBehaviorSanitizer)"
cd "$ROOT/host"
cmake --preset host
cmake --build --preset host

step "PC tools: unit tests, then the firmware in QEMU driven by vtb-runner"
ctest --preset host

if [[ "$RUN_TSAN" -eq 1 ]]; then
    step "PC tools: unit tests under ThreadSanitizer"
    cmake --preset host-tsan
    cmake --build --preset host-tsan
    # TSan breaks under the address randomisation of newer kernels, so turn
    # it off for this process.
    setarch "$(uname -m)" -R ctest --preset host-tsan
fi

step "All done"
echo "Reports: build/host/reports/report.html, report.json, junit.xml"
