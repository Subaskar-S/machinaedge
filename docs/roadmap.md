# Roadmap (deliberately not built for the hackathon)

These items were considered and cut so that the core pipeline is complete and tested.

| Item | Why it is not in the first release | Planned approach |
|---|---|---|
| Cloud hybrid deployment | The simulated machine and gateway can share one host. A split adds networking and secrets work without proving more. | Gateway at the plant, TLS outbound to a managed broker, backend and dashboard in the cloud |
| TLS and client authentication for MQTT | Demo broker runs on a private Compose network. | `mosquitto.conf` with TLS listener, per-gateway credentials, certificate rotation |
| PostgreSQL | One SQLite file per gateway is enough and keeps the edge dependency-free. | Backend archives from MQTT into PostgreSQL for fleet-wide history |
| Modbus RTU / serial and OPC UA | Modbus TCP covers the legacy-machine story. | Additional `IModbusTransport` implementations behind the same interface |
| Multi-gateway fleet management | One gateway demonstrates the design. | Gateway id is already part of every contract |
| Writing to machines | Out of scope and a safety risk. The gateway is read-only by design. | Not planned |
