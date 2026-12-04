# Changelog

All notable changes. The project follows [Conventional Commits](https://www.conventionalcommits.org/);
there is no tagged release yet, so everything is under Unreleased.

## Unreleased

### Added
- C++20 edge gateway: Modbus TCP polling (read only), register codec with byte and word order,
  Modicon and zero-based addressing, edge anomaly detection (limits, z-score) with rule-based
  diagnosis, transactional SQLite storage with a durable outbox, MQTT delivery with QoS 1.
- Python Modbus simulator with two machines and fault injection.
- FastAPI backend: REST history with cursors, WebSocket live feed, read-only SQLite, fault proxy
  with a rate limit.
- Next.js dashboard: live overview, incident banner, event log with diagnosis, connectivity chain
  that survives a broker outage, replay with scrubber and event flags.
- Docker Compose stack (simulator, gateway, backend, dashboard, Mosquitto) and an optional Caddy
  HTTPS profile.
- `make smoke`, `make e2e` (Playwright), `make demo`, `make bench`.
- JSON Schema data contracts shared by C++, Python and TypeScript.
- "Explain this event": `POST /api/ai/explain` with Gemini, labelled `ai`, or a labelled rule-based
  fallback with the reason; property tests P11 and P12.
- Live public demo at https://machinaedge.duckdns.org (Oracle Cloud Always Free VM).

### Changed
- The overview shows loading placeholders until the first status answer arrives, instead of "No
  machines yet".
- README rewritten with a table of contents, configuration and API tables, and a verified-results table.

### Fixed
- The dashboard in Docker ignored `NEXT_PUBLIC_*` build values and always called
  `http://localhost:8000`.
- During a broker outage the dashboard reported the gateway as faulted although it was storing
  normally; the backlog is now read from the database.
- Replay flags that fell close together could not all be clicked.
