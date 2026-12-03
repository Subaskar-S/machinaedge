# ADR 0002: MQTT client library, demo hosting, LLM provider

Status: accepted. Date: 2026-12-03.

## 1. C++ MQTT client: libmosquitto (not paho-mqtt-cpp)

| | libmosquitto | paho-mqtt-cpp |
|---|---|---|
| Already on the dev Mac | yes (2.1.2) | no (only the C library) |
| Debian/Ubuntu package for Docker | `libmosquitto-dev` | none in apt; needs a source build |
| QoS 1 acknowledgement signal | `on_publish(mid)` fires after PUBACK is received (documented in `libmosquitto_callbacks.h`) | futures/tokens |
| Reconnect with backoff | `mosquitto_reconnect_delay_set(delay, max, exponential)` | automatic reconnect options |
| License | EPL-2.0 OR BSD-3-Clause | EPL-2.0 |

Decision: libmosquitto, through a small `IMessageSink` interface so tests use a fake sink.
Reason: it is installed, trivial to install in Docker, and gives the one signal the outbox needs
(broker acknowledgement per message id). It is a C API, so it is wrapped in a RAII class that owns the
`mosquitto*` handle and never leaks raw pointers to callers.

## 2. Demo hosting

The simulated machine is virtual, so the whole stack can run on one host. Decision:

- Primary: `docker compose up --build` on a laptop or Linux server (works offline).
- Public demo: one small Linux VM (ARM64 or x86_64) runs the same Compose file plus a Caddy reverse proxy that
  terminates HTTPS and serves dashboard, API and WebSocket from one origin. No cross-origin WebSocket and no
  Vercel/VM split.
- The README states plainly that in a real plant the gateway runs next to the machine, and the cloud VM hosts only
  the backend and dashboard. The public demo co-locates everything because the machine is simulated.
- The Modbus and simulator-control ports are never published on the VM. Fault-injection endpoints are rate limited.
- Decision point: provision the VM only after the Compose stack works locally (task 13.6).

## 3. LLM provider (optional features only)

Decision: Google Gemini through the `google-genai` SDK. Reasons: a free API key exists, PDF files can be sent
directly (so register proposals can cite pages), and structured JSON output is supported.

- The exact model identifier is read from `MACHINAEDGE_LLM_MODEL` and chosen from the current provider documentation
  when task 14 starts. It is never hard-coded.
- Every AI feature has a labelled fallback: rule-based explanation, and for the mapping demo a recorded proposal that
  the UI marks as "sample proposal, not generated now".
- The key is read from the environment only. Without a key all monitoring features still work.
