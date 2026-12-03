# MachinaEdge product context

MachinaEdge is an open-source, offline-first industrial edge platform. It connects legacy Modbus TCP
machines to modern monitoring and AI diagnostics without hardware replacement.
Tagline: "Bring Legacy Machines Into the AI Era." Kiroween 2026 category: Resurrection.

## Differentiators (protect these when making trade-offs)

1. C++20 edge gateway owns Modbus polling, processing, anomaly detection and local storage.
2. Offline-first: telemetry is stored locally and delivered later through a durable outbox.
3. Edge anomaly detection that needs no internet and no cloud AI.
4. AI-assisted register mapping from PDF manuals, always gated by human approval.
5. Historical replay of what happened before a fault.

## Hard rules

- Cloud or LLM calls must never be required for monitoring, storage or anomaly detection.
- AI output is a proposal. Never activate an AI-generated register map or run an AI-suggested
  action without recorded human approval.
- The gateway only reads from machines. It never writes Modbus registers.
- Never claim a feature works unless an automated test or a recorded manual run proves it.
- Naming: the product is "MachinaEdge" everywhere (code, docs, topics, env vars, binaries).
