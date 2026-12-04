# Gateway benchmark

Measured 2026-12-04 00:45 UTC by `tools/bench.py` on Darwin arm64 host, Docker (Docker Desktop, 10 CPUs, aarch64).
Gateway in Docker Compose, 2 simulated machines, each polled every 100 ms, measured over 75.0 s after a 10 s warm-up. The simulator runs on the same host, so the numbers include a real Modbus TCP round trip and a real SQLite commit (`synchronous=FULL`).

| Measure | Result |
|---|---|
| Samples stored per second | 19.2 (configured: 20.0) |
| Poll-to-commit latency, p50 (worse machine) | 1.59 ms |
| Poll-to-commit latency, p99 (worse machine) | 6.65 ms |
| Poll-to-commit latency, max (worse machine) | 11.34 ms |
| Resident memory now / peak | 9.4 MiB / 9.4 MiB |
| Gateway binary (Release, in the image) | 0.66 MiB |

Poll-to-commit latency is the time of one poll cycle from the start of the Modbus read to the end of the SQLite commit, over the gateway's last 1000 cycles per machine. It is not the delay until the dashboard shows the value (that adds MQTT, the backend and the browser). Reproduce with `python tools/bench.py --poll-ms 100 --duration 75`.
