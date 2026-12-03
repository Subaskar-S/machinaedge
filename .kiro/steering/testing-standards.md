---
inclusion: fileMatch
fileMatchPattern: "**/*test*"
---

# Testing standards

- C++: GoogleTest, one test target per module, registered with CTest. Run also under
  `cmake --preset asan` (AddressSanitizer + UBSan).
- Python: pytest with type-checked tests. Hypothesis for properties.
- TypeScript: Vitest.
- Integration tests live in `tests/integration/`, carry `@pytest.mark.integration`, and run against
  the Docker Compose stack.

## What must be tested

- Register decoding: every data type, byte order, word order, scale, offset, boundary values.
  Prefer property-based tests (decode(encode(x)) == x within scaling precision).
- Anomaly detector: thresholds, z-score behaviour, warm-up period, severity ordering, no alert
  storms from a single excursion.
- Storage and outbox: durability across restart, at-least-once delivery, duplicate `message_id`
  handling, behaviour when the broker is down.
- Contracts: every example in `contracts/examples/` validates against the JSON Schema and against
  the Zod schema; every invalid example is rejected by both.
- Failure paths: connection refused, timeout, Modbus exception response, truncated frame.

## Rules

- Tests are deterministic: inject clocks and random seeds.
- A bug fix starts with a failing test.
- Report real command output. Never state "tests pass" without running them.
