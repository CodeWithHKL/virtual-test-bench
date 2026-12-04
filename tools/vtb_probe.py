#!/usr/bin/env python3
"""vtb_probe - talk to the Virtual Test Bench sensor node over its binary protocol.

Standard-library-only tool for poking the firmware by hand. Automated testing
is done by vtb-runner. See docs/protocol.md.

Examples
    vtb_probe.py info
    vtb_probe.py read 0
    vtb_probe.py fault 0 stuck
    vtb_probe.py stream 200 --seconds 3
    vtb_probe.py smoke
"""
from __future__ import annotations

import argparse
import binascii
import socket
import struct
import sys
import time
from dataclasses import dataclass

# ---- Protocol constants, kept in sync with lib/protocol/include/vtb/*.h ------

SOF = 0xA5
MAX_PAYLOAD = 64

MSG_PING, MSG_GET_INFO, MSG_READ_SENSOR, MSG_SET_FAULT = 0x01, 0x02, 0x03, 0x04
MSG_GET_STATS, MSG_STREAM, MSG_RESET = 0x05, 0x06, 0x07
MSG_RESPONSE, MSG_TELEMETRY, MSG_NACK = 0x80, 0xC0, 0xFF

NACK_UNKNOWN_TYPE, NACK_BAD_LENGTH, NACK_BAD_ARGUMENT = 1, 2, 3
NACK_NAMES = {1: "UNKNOWN_TYPE", 2: "BAD_LENGTH", 3: "BAD_ARGUMENT"}

SENSORS = ["temperature", "humidity", "supply"]
UNITS = ["°C", "%RH", "V"]

STATUS_OK, STATUS_NOT_READY, STATUS_OFFLINE = 0, 1, 2
STATUS_OUT_OF_RANGE, STATUS_SPIKE, STATUS_STUCK = 3, 4, 5
STATUS_NAMES = ["OK", "NOT_READY", "OFFLINE", "OUT_OF_RANGE", "SPIKE", "STUCK"]

FAULT_MODES = {"none": 0, "stuck": 1, "noisy": 2, "offline": 3, "forced": 4, "drift": 5}
FAULT_TARGET_SYSTEM = 0xFF
FAULT_HANG_TASK, FAULT_CRASH = 0x10, 0x11

RESET_REASONS = ["power-on", "software", "watchdog", "unknown"]


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE, which is binascii.crc_hqx with init 0xFFFF."""
    return binascii.crc_hqx(data, 0xFFFF)


def encode(msg_type: int, seq: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too long")
    body = bytes([len(payload), seq & 0xFF, msg_type]) + payload
    return bytes([SOF]) + body + struct.pack("<H", crc16(body))


@dataclass
class Frame:
    type: int
    seq: int
    payload: bytes


class Parser:
    """Byte-at-a-time parser, mirroring lib/protocol/src/protocol.c."""

    def __init__(self) -> None:
        self.buf = bytearray()
        self.crc_errors = 0

    def feed(self, data: bytes) -> list[Frame]:
        self.buf += data
        frames = []
        while True:
            start = self.buf.find(bytes([SOF]))
            if start < 0:
                self.buf.clear()
                return frames
            del self.buf[:start]
            if len(self.buf) < 2:
                return frames
            length = self.buf[1]
            if length > MAX_PAYLOAD:
                del self.buf[:1]
                continue
            total = length + 6
            if len(self.buf) < total:
                return frames
            body = bytes(self.buf[1:4 + length])
            (crc,) = struct.unpack_from("<H", self.buf, 4 + length)
            if crc == crc16(body):
                frames.append(Frame(type=body[2], seq=body[1], payload=body[3:]))
                del self.buf[:total]
            else:
                self.crc_errors += 1
                del self.buf[:1]  # resynchronise on the next SOF


class NackError(Exception):
    def __init__(self, req_type: int, code: int) -> None:
        super().__init__(f"NACK for 0x{req_type:02X}: {NACK_NAMES.get(code, code)}")
        self.code = code


class Link:
    """TCP connection to QEMU's UART1."""

    def __init__(self, host: str, port: int, connect_timeout: float = 10.0) -> None:
        deadline = time.monotonic() + connect_timeout
        while True:
            try:
                self.sock = socket.create_connection((host, port), timeout=1.0)
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.1)
        self.parser = Parser()
        self.pending: list[Frame] = []
        self.telemetry: list[Frame] = []
        self.seq = 0

    def close(self) -> None:
        self.sock.close()

    def send_raw(self, data: bytes) -> None:
        self.sock.sendall(data)

    def send(self, msg_type: int, payload: bytes = b"") -> int:
        self.seq = (self.seq + 1) & 0xFF
        self.send_raw(encode(msg_type, self.seq, payload))
        return self.seq

    def read_frame(self, timeout: float) -> Frame | None:
        """Next frame, or None on timeout. Raises ConnectionError if QEMU closed the link."""
        deadline = time.monotonic() + timeout
        while not self.pending:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None
            self.sock.settimeout(remaining)
            try:
                data = self.sock.recv(4096)
            except socket.timeout:
                return None
            if not data:
                raise ConnectionError("link closed")
            self.pending.extend(self.parser.feed(data))
        return self.pending.pop(0)

    def request(self, msg_type: int, payload: bytes = b"", timeout: float = 1.0) -> bytes:
        """Send a request and return the payload of the response with the same SEQ."""
        seq = self.send(msg_type, payload)
        deadline = time.monotonic() + timeout
        while True:
            frame = self.read_frame(max(0.0, deadline - time.monotonic()))
            if frame is None:
                raise TimeoutError(f"no response to 0x{msg_type:02X}")
            if frame.type == MSG_TELEMETRY:
                self.telemetry.append(frame)
            elif frame.seq != seq:
                continue  # stale response to an earlier request
            elif frame.type == MSG_NACK:
                raise NackError(frame.payload[0], frame.payload[1])
            elif frame.type == (msg_type | MSG_RESPONSE):
                return frame.payload

    def request_retry(self, msg_type: int, payload: bytes = b"", total_timeout: float = 5.0) -> bytes:
        """Keep retrying, e.g. while the device reboots."""
        deadline = time.monotonic() + total_timeout
        while True:
            try:
                return self.request(msg_type, payload, timeout=0.3)
            except TimeoutError:
                if time.monotonic() > deadline:
                    raise

    # ---- Typed helpers ------------------------------------------------------

    def info(self, retry: float = 0.0) -> dict:
        p = self.request_retry(MSG_GET_INFO, total_timeout=retry) if retry else self.request(MSG_GET_INFO)
        proto, major, minor, patch, sensors, reason = struct.unpack_from("<6B", p, 0)
        boot_count, uptime = struct.unpack_from("<II", p, 6)
        return dict(protocol=proto, version=f"{major}.{minor}.{patch}", sensors=sensors,
                    reset_reason=reason, boot_count=boot_count, uptime_ms=uptime)

    def read_sensor(self, sensor_id: int) -> dict:
        p = self.request(MSG_READ_SENSOR, bytes([sensor_id]))
        sid, status, value, ts, count = struct.unpack("<BBiII", p)
        return dict(id=sid, status=status, value=value, timestamp_ms=ts, samples=count)

    def set_fault(self, target: int, mode: int, param: int = 0) -> None:
        self.request(MSG_SET_FAULT, struct.pack("<BBi", target, mode, param))

    def stats(self) -> dict:
        p = self.request(MSG_GET_STATS)
        names = ["rx_frames", "rx_crc_errors", "rx_len_errors", "rx_timeouts", "rx_overflows",
                 "tx_frames", "nacks", "sensor_samples"]
        values = struct.unpack_from("<8I", p, 0)
        stacks = struct.unpack_from("<3H", p, 32)
        result = dict(zip(names, values))
        result.update(stack_free_sensor=stacks[0], stack_free_comm=stacks[1],
                      stack_free_supervisor=stacks[2])
        return result

    def stream(self, period_ms: int) -> None:
        self.request(MSG_STREAM, struct.pack("<H", period_ms))

    def collect_telemetry(self, seconds: float) -> list[Frame]:
        deadline = time.monotonic() + seconds
        while (remaining := deadline - time.monotonic()) > 0:
            frame = self.read_frame(remaining)
            if frame is not None and frame.type == MSG_TELEMETRY:
                self.telemetry.append(frame)
        frames, self.telemetry = self.telemetry, []
        return frames


def format_value(sensor_id: int, value: int) -> str:
    return f"{value / 1000:.3f} {UNITS[sensor_id]}"


def decode_telemetry(frame: Frame) -> str:
    (ts,) = struct.unpack_from("<I", frame.payload, 0)
    parts = []
    for i in range(len(SENSORS)):
        status, value = struct.unpack_from("<Bi", frame.payload, 4 + i * 5)
        parts.append(f"{SENSORS[i]}={format_value(i, value)} [{STATUS_NAMES[status]}]")
    return f"t={ts / 1000:8.3f}s  " + "  ".join(parts)


# ---- Smoke test ----------------------------------------------------------------

class Smoke:
    """Runs named checks, prints PASS/FAIL for each, and counts failures."""

    def __init__(self, link: Link) -> None:
        self.link = link
        self.failures = 0

    def check(self, name: str, fn) -> None:
        try:
            fn()
            print(f"[PASS] {name}", flush=True)
        except Exception as exc:  # noqa: BLE001 - report every kind of failure
            self.failures += 1
            print(f"[FAIL] {name}: {type(exc).__name__}: {exc}", flush=True)

    def wait_status(self, sensor_id: int, status: int, timeout: float) -> dict:
        deadline = time.monotonic() + timeout
        while True:
            reading = self.link.read_sensor(sensor_id)
            if reading["status"] == status:
                return reading
            if time.monotonic() > deadline:
                raise AssertionError(f"{SENSORS[sensor_id]} status {STATUS_NAMES[reading['status']]}, "
                                     f"expected {STATUS_NAMES[status]}")
            time.sleep(0.05)

    def expect_nack(self, code: int, msg_type: int, payload: bytes = b"") -> None:
        try:
            self.link.request(msg_type, payload)
        except NackError as exc:
            assert exc.code == code, f"NACK code {exc.code}, expected {code}"
            return
        raise AssertionError("expected a NACK, got a normal response")


def run_smoke(link: Link, with_crash: bool) -> int:
    s = Smoke(link)
    expected_boot = 1

    def ping():
        assert link.request(MSG_PING, b"hello") == b"hello"

    def info_after_power_on():
        info = link.info(retry=3.0)
        assert info["protocol"] == 1, info
        assert info["sensors"] == 3, info
        assert RESET_REASONS[info["reset_reason"]] == "power-on", info
        assert info["boot_count"] == 1, info

    def all_sensors_ok():
        bands = [(20000, 30000), (45000, 65000), (3200, 3400)]
        for i, (lo, hi) in enumerate(bands):
            r = s.wait_status(i, STATUS_OK, timeout=1.0)
            assert lo <= r["value"] <= hi, f"{SENSORS[i]} = {r['value']} outside {lo}..{hi}"

    def corrupted_crc_is_dropped():
        before = link.stats()["rx_crc_errors"]
        frame = bytearray(encode(MSG_PING, 0x42, b"x"))
        frame[-1] ^= 0xFF
        link.send_raw(bytes(frame))
        assert link.read_frame(0.3) is None, "device answered a corrupted frame"
        assert link.stats()["rx_crc_errors"] == before + 1

    def truncated_frame_times_out():
        before = link.stats()["rx_timeouts"]
        link.send_raw(bytes([SOF, 5, 0x01]))  # header only, then silence
        time.sleep(0.2)
        assert link.request(MSG_PING, b"ok") == b"ok"
        assert link.stats()["rx_timeouts"] == before + 1

    def fault_cycle(sensor_id: int, mode: str, param: int, expected: int, timeout: float):
        def run():
            link.set_fault(sensor_id, FAULT_MODES[mode], param)
            s.wait_status(sensor_id, expected, timeout)
            link.set_fault(sensor_id, FAULT_MODES["none"])
            s.wait_status(sensor_id, STATUS_OK, timeout=1.5)
        return run

    def streaming():
        link.stream(100)
        frames = link.collect_telemetry(1.0)
        link.stream(0)
        assert 8 <= len(frames) <= 12, f"{len(frames)} telemetry frames in 1 s at 100 ms"
        late = link.collect_telemetry(0.3)
        assert not late, f"{len(late)} telemetry frames after streaming stopped"

    def software_reset():
        nonlocal expected_boot
        link.request(MSG_RESET)
        expected_boot += 1
        time.sleep(0.2)
        info = link.info(retry=5.0)
        assert RESET_REASONS[info["reset_reason"]] == "software", info
        assert info["boot_count"] == expected_boot, info

    def watchdog_recovers_hung_task():
        nonlocal expected_boot
        link.set_fault(FAULT_TARGET_SYSTEM, FAULT_HANG_TASK)
        time.sleep(0.3)
        try:
            link.request(MSG_PING, b"?", timeout=0.3)
            raise AssertionError("device still answering while its tasks are starved")
        except TimeoutError:
            pass
        expected_boot += 1
        info = link.info(retry=5.0)
        assert RESET_REASONS[info["reset_reason"]] == "watchdog", info
        assert info["boot_count"] == expected_boot, info

    def crash_stops_device():
        link.set_fault(FAULT_TARGET_SYSTEM, FAULT_CRASH)
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline:
            try:
                link.read_frame(0.5)
            except (ConnectionError, OSError):
                return
        raise AssertionError("link still open 3 s after the crash request")

    s.check("ping echoes its payload", ping)
    s.check("info after power-on", info_after_power_on)
    s.check("all sensors OK and in their normal range", all_sensors_ok)
    s.check("NACK: unknown message type", lambda: s.expect_nack(NACK_UNKNOWN_TYPE, 0x55))
    s.check("NACK: wrong payload length", lambda: s.expect_nack(NACK_BAD_LENGTH, MSG_READ_SENSOR))
    s.check("NACK: invalid sensor id", lambda: s.expect_nack(NACK_BAD_ARGUMENT, MSG_READ_SENSOR, b"\x09"))
    s.check("corrupted CRC: frame dropped and counted", corrupted_crc_is_dropped)
    s.check("truncated frame: dropped after timeout", truncated_frame_times_out)
    s.check("fault STUCK -> detected as STUCK", fault_cycle(0, "stuck", 0, STATUS_STUCK, 3.5))
    s.check("fault FORCED 200 °C -> OUT_OF_RANGE", fault_cycle(0, "forced", 200000, STATUS_OUT_OF_RANGE, 1.0))
    s.check("fault OFFLINE -> OFFLINE", fault_cycle(1, "offline", 0, STATUS_OFFLINE, 1.0))
    s.check("fault NOISY +/-1 V -> SPIKE", fault_cycle(2, "noisy", 1000, STATUS_SPIKE, 3.0))
    s.check("telemetry stream at 100 ms", streaming)
    s.check("software reset: reboots, reason recorded", software_reset)
    s.check("hung task: watchdog resets the chip", watchdog_recovers_hung_task)
    s.check("protocol still healthy after resets", ping)
    if with_crash:
        s.check("crash: HardFault handler stops the device", crash_stops_device)

    print(f"\n{s.failures} failure(s)" if s.failures else "\nall smoke checks passed")
    return 1 if s.failures else 0


# ---- Command line ----------------------------------------------------------------

def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5555)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    sub.add_parser("info")
    sub.add_parser("stats")
    p = sub.add_parser("read")
    p.add_argument("sensor", type=int, nargs="?")
    p = sub.add_parser("fault", help="inject a sensor fault: fault <sensor> <mode> [param]")
    p.add_argument("sensor", type=int)
    p.add_argument("mode", choices=FAULT_MODES)
    p.add_argument("param", type=int, nargs="?", default=0)
    sub.add_parser("hang", help="make the sensor task hang (watchdog test)")
    sub.add_parser("crash", help="make the firmware crash (HardFault test)")
    sub.add_parser("reset")
    p = sub.add_parser("stream")
    p.add_argument("period_ms", type=int)
    p.add_argument("--seconds", type=float, default=5.0)
    p = sub.add_parser("smoke", help="run the protocol smoke test")
    p.add_argument("--crash", action="store_true", help="finish with a deliberate crash")
    args = ap.parse_args()

    link = Link(args.host, args.port)
    try:
        if args.cmd == "ping":
            t0 = time.perf_counter()
            link.request(MSG_PING, b"ping")
            print(f"pong in {(time.perf_counter() - t0) * 1000:.1f} ms")
        elif args.cmd == "info":
            info = link.info()
            info["reset_reason"] = RESET_REASONS[info["reset_reason"]]
            for k, v in info.items():
                print(f"{k:>13}: {v}")
        elif args.cmd == "stats":
            for k, v in link.stats().items():
                print(f"{k:>22}: {v}")
        elif args.cmd == "read":
            ids = [args.sensor] if args.sensor is not None else range(len(SENSORS))
            for i in ids:
                r = link.read_sensor(i)
                print(f"{SENSORS[i]:>11}: {format_value(i, r['value']):>12}  "
                      f"[{STATUS_NAMES[r['status']]}]  sample #{r['samples']}")
        elif args.cmd == "fault":
            link.set_fault(args.sensor, FAULT_MODES[args.mode], args.param)
            print("ok")
        elif args.cmd == "hang":
            link.set_fault(FAULT_TARGET_SYSTEM, FAULT_HANG_TASK)
            print("ok: the watchdog should reset the device in about 1 s")
        elif args.cmd == "crash":
            link.set_fault(FAULT_TARGET_SYSTEM, FAULT_CRASH)
            print("ok")
        elif args.cmd == "reset":
            link.request(MSG_RESET)
            print("ok")
        elif args.cmd == "stream":
            link.stream(args.period_ms)
            deadline = time.monotonic() + args.seconds
            while (remaining := deadline - time.monotonic()) > 0:
                frame = link.read_frame(remaining)
                if frame is not None and frame.type == MSG_TELEMETRY:
                    print(decode_telemetry(frame))
            link.stream(0)
        elif args.cmd == "smoke":
            return run_smoke(link, with_crash=args.crash)
    except NackError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    finally:
        link.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
