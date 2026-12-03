# MachinaEdge

> Bring Legacy Machines Into the AI Era.

MachinaEdge is an open-source, offline-first industrial edge platform. A C++20 gateway reads legacy
Modbus TCP machines, detects anomalies locally, stores everything in SQLite and forwards it over
MQTT whenever a connection exists. Kiroween 2026, category: Resurrection.

**Status: in development.** Done and tested: engineering foundation, data contracts, two-machine Modbus simulator with
fault injection, C++ register codec, address conversion, machine config loader Modbus TCP polling (libmodbus, tested
against the real simulator) and transactional SQLite storage with a durable outbox. In progress: anomaly detection,
gateway runtime, MQTT delivery, backend, dashboard.

## Documentation

- [Architecture](docs/architecture.md)
- [Data contracts](docs/data-contracts.md)
- [Modbus conventions](docs/modbus-conventions.md)
- [ADR 0001: engineering standards](docs/adr/0001-engineering-standards.md)
- [How Kiro was used](docs/kiro-usage.md)
- Spec: [`.kiro/specs/machinaedge-platform/`](.kiro/specs/machinaedge-platform/requirements.md)

## Development setup (macOS Apple Silicon or Linux)

Requirements: CMake >= 3.25, Ninja, a C++20 compiler, GoogleTest, [uv](https://docs.astral.sh/uv/),
Node >= 22 with pnpm.

```bash
make bootstrap   # Python 3.12 venv, pnpm packages, git hooks
make check       # every quality gate
make help        # list targets
```

## License

MIT. See [LICENSE](LICENSE).
