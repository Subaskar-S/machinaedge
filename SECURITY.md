# Security policy

## Reporting a vulnerability

Please report it privately through GitHub: **Security** tab, **Report a vulnerability** on
<https://github.com/Subaskar-S/machinaedge>. Do not open a public issue. Include what you found, how
to reproduce it and what you expect the impact to be. You will get an answer as soon as the
maintainer can read it; this is a hackathon-stage project with one maintainer, so there is no
service-level promise.

## Scope and security model

MachinaEdge is a demo-stage platform. What it does and does not protect:

| Area | State |
|---|---|
| Machines | The gateway only reads (Modbus function codes 3 and 4). A test checks the source for write codes. |
| Database | One writer (the gateway). The backend opens SQLite with `mode=ro` and bound parameters only. |
| API input | Every query parameter is validated; timestamps must be UTC. Errors use a fixed contract and never leak internal text. |
| Dashboard input | Every network payload is parsed with Zod; a payload that breaks the contract is not rendered. |
| Demo fault buttons | They change **simulated** machines only, and are rate limited (`MACHINAEDGE_FAULT_RATE_PER_MINUTE`). |
| Secrets | Read from the environment (`.env`, ignored by git). A pre-commit hook rejects private keys and a Kiro hook blocks writes to `.env`. |

**Known limits, on purpose, for the demo:**

- The Mosquitto broker accepts anonymous clients and has no TLS. It must not be reachable from
  outside the host. The Compose file publishes it on `127.0.0.1` only, and the public profile
  publishes only Caddy (80 and 443). Before any real deployment: `allow_anonymous false`, a password
  file, TLS (see [roadmap](docs/roadmap.md)).
- The API has no user authentication. Anyone who can reach it can read telemetry and press the demo
  fault buttons.
- Modbus has no authentication by design of the protocol. Keep the Modbus port inside a private network.

## Supported versions

Only the latest commit on `main`.
