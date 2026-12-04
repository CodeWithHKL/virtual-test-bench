# VTB binary protocol, version 1

The PC talks to the sensor node over UART1. Under QEMU, UART1 is a TCP socket. The PC sends **requests**, and the device answers each one with a **response** or a **NACK**. When streaming is on, the device also sends **telemetry** frames on its own.

The reference implementations are [`firmware/lib/protocol`](../firmware/lib/protocol) (C, shared by the firmware and the PC tools) and [`tools/vtb_probe.py`](../tools/vtb_probe.py) (Python).

## Frame format

```
+------+-----+-----+------+-----------------+--------+--------+
| SOF  | LEN | SEQ | TYPE | PAYLOAD (LEN B) | CRC lo | CRC hi |
| 0xA5 |     |     |      | 0..64 bytes     |        |        |
+------+-----+-----+------+-----------------+--------+--------+
```

| Field | Size | Description |
|---|---|---|
| SOF | 1 | Start of frame, always `0xA5`. The receiver skips bytes until it sees one. |
| LEN | 1 | Payload length, 0–64. A larger value is rejected immediately. |
| SEQ | 1 | Sequence number chosen by the sender. A response carries the request's SEQ. |
| TYPE | 1 | Message type (below). |
| PAYLOAD | LEN | Message-specific. All multi-byte fields are **little-endian**. |
| CRC | 2 | CRC-16/CCITT-FALSE (poly `0x1021`, init `0xFFFF`) over LEN, SEQ, TYPE and PAYLOAD. |

**Error handling on the device**
- A frame with a bad CRC is dropped silently and counted in `rx_crc_errors`. The sender times out and retries.
- A frame with LEN > 64 is dropped and counted in `rx_len_errors`.
- A frame that goes quiet for 50 ms is dropped and counted in `rx_timeouts`.
- Bytes that arrive while the receive buffer is full are lost and counted in `rx_overflows`.

## Messages

| Type | Name | Request payload | Response payload |
|---|---|---|---|
| `0x01` | PING | 0–64 bytes | same bytes (echo) |
| `0x02` | GET_INFO | none | see below (14 B) |
| `0x03` | READ_SENSOR | `u8 sensor_id` | see below (14 B) |
| `0x04` | SET_FAULT | `u8 target, u8 mode, i32 param` | none |
| `0x05` | GET_STATS | none | see below (38 B) |
| `0x06` | STREAM | `u16 period_ms` (0 = stop, 50–10000) | none |
| `0x07` | RESET | none | none, then the device resets |
| `0xC0` | TELEMETRY | sent by the device | see below (19 B) |
| `0xFF` | NACK | sent by the device | `u8 request_type, u8 error` |

A response's type is the request type ORed with `0x80`, so GET_INFO `0x02` is answered with `0x82`.

NACK error codes are `1` unknown type, `2` wrong payload length and `3` invalid argument.

### GET_INFO response
| Offset | Type | Field |
|---|---|---|
| 0 | u8 | protocol version (1) |
| 1–3 | u8 × 3 | firmware version major, minor, patch |
| 4 | u8 | number of sensors |
| 5 | u8 | last reset reason (`0` power-on, `1` software, `2` watchdog, `3` unknown) |
| 6 | u32 | boot count since power-on |
| 10 | u32 | uptime, ms |

### READ_SENSOR response
| Offset | Type | Field |
|---|---|---|
| 0 | u8 | sensor id |
| 1 | u8 | status |
| 2 | i32 | value, milli-units |
| 6 | u32 | sample time, ms since boot |
| 10 | u32 | samples taken |

The sensors are `0` temperature (m°C), `1` humidity (m%RH) and `2` supply voltage (mV).

The status comes from the firmware's diagnostics.

| Value | Name | Meaning |
|---|---|---|
| 0 | OK | |
| 1 | NOT_READY | no sample yet |
| 2 | OFFLINE | sensor did not respond |
| 3 | OUT_OF_RANGE | outside the sensor's physical range |
| 4 | SPIKE | changed faster than physically plausible between two samples |
| 5 | STUCK | identical value for 20 samples (2 s), which real, noisy signals never do |

| Sensor | Range | Max change per sample (100 ms) |
|---|---|---|
| temperature | −40 to 125 °C | 5 °C |
| humidity | 0 to 100 %RH | 10 %RH |
| supply | 3.0 to 3.6 V | 0.2 V |

### SET_FAULT request
Sensor faults use the sensor id as `target`.

| Mode | Name | Effect | `param` |
|---|---|---|---|
| 0 | NONE | clear the fault | – |
| 1 | STUCK | value freezes | – |
| 2 | NOISY | adds random noise | ± amplitude, milli-units |
| 3 | OFFLINE | sensor stops responding | – |
| 4 | FORCED_VALUE | reports exactly `param` | value, milli-units |
| 5 | DRIFT | value drifts steadily | milli-units per second |

System faults use `0xFF` as `target`.

| Mode | Name | Effect |
|---|---|---|
| `0x10` | HANG_TASK | the sensor task enters an endless loop. The watchdog should reset the device in about 1 s. |
| `0x11` | CRASH | executes an undefined instruction. The HardFault handler reports it and QEMU exits with code 3. |

### GET_STATS response
| Offset | Type | Field |
|---|---|---|
| 0 | u32 | frames received |
| 4 | u32 | CRC errors |
| 8 | u32 | length errors |
| 12 | u32 | inter-byte timeouts |
| 16 | u32 | receive overflows |
| 20 | u32 | frames sent (including this response) |
| 24 | u32 | NACKs sent |
| 28 | u32 | sensor sampling cycles |
| 32 | u16 × 3 | minimum free stack ever, in words, for the sensor, comm and supervisor tasks |

### TELEMETRY
| Offset | Type | Field |
|---|---|---|
| 0 | u32 | timestamp, ms since boot |
| 4 + 5·n | u8 | status of sensor n |
| 5 + 5·n | i32 | value of sensor n |

TELEMETRY frames use their own SEQ counter.
