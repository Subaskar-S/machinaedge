# Modbus conventions

Applies to the C++ gateway, the Python simulator and every machine config.

## Transport

| Item | Value |
|---|---|
| Protocol | Modbus TCP |
| Simulator port | 5020 (unprivileged). Real devices usually use 502. |
| Unit id | Per machine, configurable (simulator default 1) |
| Exposure | Never published beyond localhost. The dashboard never talks Modbus. |

## Function codes

| Code | Use | Allowed |
|---|---|---|
| 3 | Read holding registers | yes |
| 4 | Read input registers | yes |
| 6, 16 and all other writes | Write registers | **no**. The gateway is read-only. |

## Address conventions

Config field `address_convention` is mandatory. Never guess it from the number.

| Convention | Meaning | Example | PDU address on the wire |
|---|---|---|---|
| `pdu` | Zero-based address as sent in the request | `0` | 0 |
| `modicon_4xxxx` | Human reference from a manual. 5 digits `40001-49999` or 6 digits `400001-465536` | `40001` | 0 |

Conversion: PDU = reference minus 40001 (5 digits) or minus 400001 (6 digits). The config loader
rejects values outside the range for the declared convention. Some manuals use zero-based numbers
that print as `40000`. That is why a human must review every AI-proposed mapping.

## Data types, byte order, word order

| `data_type` | Registers | Notes |
|---|---|---|
| `uint16`, `int16` | 1 | Two's complement for `int16` |
| `uint32`, `int32` | 2 | Needs `word_order` |
| `float32` | 2 | IEEE 754. Needs `word_order` |

- Modbus transmits each 16-bit register big-endian. `byte_order: "little"` swaps the two bytes
  inside each register for non-conforming devices. Default `big`.
- `word_order: "big"` means the high 16-bit word is in the lower address. `"little"` is the reverse
  (often called "CDAB"). Default `big`.

## Scaling

`engineering_value = raw * scale + offset`. `scale` must not be 0. Units are the canonical units in
`docs/data-contracts.md`. Convert in the gateway, never downstream.

## Rules enforced by the config loader

`schema` rules live in `machine-config.v1.schema.json`; the C++ loader enforces the same plus the cross-field rules
below. A machine with any problem is not polled and every problem is reported with its JSON path.

| Rule | Why |
|---|---|
| `modicon_4xxxx` requires `function_code` 3 | 4xxxx references are holding registers. Use `pdu` for input registers. |
| Address range follows the convention (`pdu` 0-65535, Modicon 40001-49999 or 400001-465536) | Catches 40000 and other off-by-one values. |
| `address + width` must not pass register 65535 | A 32-bit value at 65535 would wrap. |
| Registers with the same function code must not overlap; a metric is mapped once | Prevents two metrics reading the same words. |
| `temperature`, `vibration`, `pressure`, `motor_speed` must be mapped | `telemetry.v1` requires them. |
| `unit` must be the canonical unit of the metric | A temperature in `bar` is rejected. |
| Thresholds and diagnosis rules may only reference mapped metrics; low limits below high limits | Prevents rules that can never fire or always fire. |
| `provenance.origin = ai_mapping` needs `proposal_id`, `approved_by` and a UTC `approved_at` | Requirement 3.4: AI output is never active without human approval. |
| Duplicate `machine_id`, or two machines on one host, port and unit id | Prevents silent data mix-ups. |

Optional environment override: `MACHINAEDGE_MODBUS_HOST` replaces `connection.host` for every machine.

## Timing

| Setting | Config field | Range | Default |
|---|---|---|---|
| Connect and response timeout | `timeout_ms` | 100-60000 | required |
| Poll interval | `poll_interval_ms` | 100-60000 | required |
| Failed polls tolerated before `disconnected` | `max_retries` | 0-100 | 3 |
| Retry backoff (exponential, capped at 30 s) | `retry_backoff_ms` | 100-60000 | 500 |

Every socket operation uses a timeout. No call may block the polling thread indefinitely.
Contiguous registers are read in one request (at most 125 registers per request).

## Link state and retry schedule (implemented in `Poller`)

| Consecutive failed polls | State |
|---|---|
| none yet, never succeeded | `disconnected` |
| after a success | `connected` |
| 1 to `max_retries` | `degraded` |
| more than `max_retries` | `disconnected` |

With `max_retries: 0` the first failure disconnects. The next poll happens after `poll_interval_ms` while healthy and
after `retry_backoff_ms * 2^(failures-1)`, capped at 30 s, while failing. One success resets everything. Only stream
errors (timeout, reset, protocol, I/O) drop the TCP connection; a Modbus exception keeps it.

A float32 value that is NaN or infinite cannot be reported as a number, so the whole poll produces no sample
(`invalid_data`) and counts as a failure. It is never replaced by a default.

## Invalid data handling

| Situation | Behaviour |
|---|---|
| Connection refused / timeout / truncated frame | No telemetry sample. Increment `consecutive_failures`. State becomes `degraded`, then `disconnected`. Emit `communication_loss` anomaly after the configured limit. Reconnect with backoff. |
| Modbus exception response | Log the exception code, treat as a failed read. |
| Value outside `valid_min`/`valid_max` | Store the sample with `quality: "suspect"`. Exclude from anomaly baseline. Never silently clamp. |
| No successful read for `3 * poll_interval_ms` | `stale_data` anomaly. |

## Reference simulator register maps

One Modbus TCP port (5020) serves both simulated machines, selected by unit id, like a serial-to-TCP gateway.
Both blocks are read-only. Function codes 3 and 4 return the same registers. Reading outside a block returns
exception 2 (Illegal Data Address) and any write is rejected with the same exception.

### machine-01 (unit id 1): scaled `uint16`, `address_convention: pdu`

| PDU | Metric | Scale | Unit | Example raw -> value |
|---|---|---|---|---|
| 0 | temperature | 0.1 | celsius | 652 -> 65.2 |
| 1 | vibration | 0.01 | mm/s | 210 -> 2.10 |
| 2 | pressure | 0.01 | bar | 450 -> 4.50 |
| 3 | motor_speed | 1 | rpm | 1450 -> 1450 |
| 4 | current | 0.1 | ampere | 84 -> 8.4 |
| 5 | voltage | 0.1 | volt | 2300 -> 230.0 |

### legacy-press-02 (unit id 3): `float32`, little word order ("CDAB")

The manual lists these as Modicon references. The gateway config uses `address_convention: modicon_4xxxx`.

| Manual reference | PDU | Metric | Type | Word order | Unit |
|---|---|---|---|---|---|
| 40001 | 0 | temperature | float32 | little | celsius |
| 40003 | 2 | pressure | float32 | little | bar |
| 40005 | 4 | vibration | float32 | little | mm/s |
| 40007 | 6 | motor_speed | uint16 (scale 1) | n/a | rpm |

Example: 58.0 is IEEE 754 `0x42680000`. With little word order the device sends the low word first, so the
registers read `[0x0000, 0x4268]` (decimal `[0, 17000]`).

## Simulator control interface (port 5021, internal network only)

| Method and path | Purpose |
|---|---|
| `GET /health` | Liveness |
| `GET /machines` | Mode and noise-free values per machine |
| `POST /machines/{machine_id}/fault` | Body `{"fault": "bearing_wear", "ramp_seconds": 8}` |
| `DELETE /machines/{machine_id}/fault` | Return to normal |

Faults: machine-01 `bearing_wear`, `overheating`, `pressure_loss`. legacy-press-02 `bearing_wear`, `overheating`.
The mode is never exposed through Modbus registers. Errors use the `error-response.v1` body.
