# ADR 0001: Repository engineering standards

Status: accepted. Date: 2026-12-03.

## Decisions

| Area | Decision |
|---|---|
| C++ | C++20 only, no extensions. CMake >= 3.25 + Ninja. Presets: `dev`, `asan`, `release`, `ci`. |
| C++ tools | clang-format and clang-tidy pinned to 22.1.8 as PyPI wheels in `uv.lock`, so Mac and CI format identically. |
| Warnings | Strict warnings always on. `-Werror` only in the `ci` preset. clang-tidy reports but does not fail yet. Promote selected checks to errors once the code base exists. |
| Sanitizers | AddressSanitizer + UBSan via `asan` preset, run in CI. |
| Python | 3.12 managed by uv. Ruff (lint + format), mypy strict, pytest, Hypothesis. |
| TypeScript | strict, `noUncheckedIndexedAccess`, `exactOptionalPropertyTypes`. ESLint strict type-checked, Prettier, Vitest, Zod. |
| Contracts | JSON Schema draft 2020-12 is the single source of truth. Python (jsonschema) and TypeScript (Ajv + Zod) tests check the same examples. |
| Git | Conventional Commits enforced by pre-commit. MIT license (required by the hackathon). |

## Deviations from the first proposal

- Public headers live in `edge/include/machinaedge/` instead of flat `edge/include/`, to avoid
  include-name collisions.
- Telemetry payload uses `metrics` (object) instead of `telemetry`, and adds `message_id`,
  `gateway_id`, `sequence`, and `quality`, which the outbox and replay need.
- MISRA and AUTOSAR are not adopted. The C++ Core Guidelines subset in clang-tidy is used.

## Consequences

- Contract changes cost an edit to the schema, the examples and the Zod file. Accepted to keep the
  three languages consistent.
- clang-tidy output must be reviewed manually until checks are promoted to errors.
