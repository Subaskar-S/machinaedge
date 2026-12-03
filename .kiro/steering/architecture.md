# MachinaEdge architecture rules

Full detail: #[[file:docs/architecture.md]]

```
Python simulator --Modbus TCP:5020--> C++ gateway --> SQLite (single writer: gateway)
                                          |                |
                                          +--> MQTT:1883 --+--> FastAPI --> Next.js
```

## Ownership

- C++ gateway: Modbus polling, scaling, validation, anomaly detection, SQLite writes, MQTT publish,
  outbox. Python must never replace any of these.
- Python: simulator, FastAPI backend, AI document processing.
- Next.js: presentation only. No business rules that the gateway also needs.

## Rules

- SQLite has exactly one writer: the gateway. Other services open it read-only (WAL mode,
  named Docker volume, never a macOS bind mount).
- Every MQTT message and outbox row carries a unique `message_id`. Consumers de-duplicate.
- The dashboard talks to FastAPI only, never to the gateway or the Modbus port.
- Containers address each other by Compose service name, never `localhost`.
- Configuration comes from environment variables and config files, never from source code.
- Modbus port 5020 is never published beyond localhost.
- Prefer a small reliable design over a larger one. No microservice or abstraction without a need.
