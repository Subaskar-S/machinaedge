# How Kiro was used to build MachinaEdge

Working log for the Kiroween 2026 submission write-up. Facts only. Items marked **TO RECORD** have not
happened yet and must be filled with real observations before submission. Do not publish guesses.

## Kiro surfaces used

| Surface | Used for | Notes |
|---|---|---|
| Kiro IDE (macOS, Apple Silicon) | Everything so far: specs, steering, hooks, agents, MCP, implementation | Autopilot for implementation, Supervised mode was tried first (see Steering/limits below) |
| Kiro CLI | **TO RECORD** (not used yet) | |
| Kiro Web / Crew | **TO RECORD** (not used yet) | |

## Spec-driven development

- Spec: `.kiro/specs/machinaedge-platform/` with 14 requirements in EARS form, a design containing 10 numbered
  correctness properties (P1 to P10), and a task list ordered by risk and demo value.
- Structure choice: one platform spec, with each property mapped to a requirement and to an optional PBT task, so
  requirements, tests and tasks trace to each other.
- Before the spec, the foundation (build, tooling, contracts) was built and verified so later tasks start from a
  green repository (`make check`).
- Comparison with vibe coding: **TO RECORD** after implementing at least two spec tasks. Capture concrete
  examples (a defect the spec prevented, rework avoided, time per task).

## Steering

Files in `.kiro/steering/`: `product.md`, `architecture.md`, `coding-standards.md` (always included),
`testing-standards.md` and `data-contracts.md` (included only when matching files are in context).

- Strategy: encode rules that an agent would otherwise get wrong (Modbus address off-by-one, single SQLite writer,
  no Modbus writes, AI proposals need approval, UTC timestamps) instead of general advice. Conditional inclusion keeps
  context small.
- Biggest-difference evidence: **TO RECORD** (compare a generated module with and without the steering rule).

## Agent hooks (`.kiro/hooks/`)

| Hook | Trigger | Effect |
|---|---|---|
| `cpp-format-on-save` | PostFileSave on `edge/**/*.{cpp,hpp}` | Runs `make cpp-format-check` |
| `contracts-agree-on-save` | PostFileSave on contract schemas, examples, Zod | Runs Python and TypeScript contract tests so languages cannot drift |
| `quality-gate-on-stop` | Stop | Runs format, lint, type and unit gates. On failure the agent keeps working with the output |
| `block-secret-writes` | PreToolUse on write tools | Rejects writes to `.env` and `.env.*`, allows `.env.example` |
| `verify-after-spec-task` | PostTaskExec | Runs C++, Python, TypeScript tests after every spec task |

Observed so far:
- `block-secret-writes` was tested with sample inputs: `.env` and `.env.local` blocked (exit 2), `.env.example` and
  `environment.ts` allowed. The first version wrongly blocked `.env.example`; the test found it.
- The Stop-gate command, run by hand, failed on two real Ruff errors in `tools/mcp/sqlite_readonly.py` and passed after
  the fix.
- Impact over a full build: **TO RECORD**.

## Custom agents (`.kiro/agents/`)

| Agent | Role | Boundaries |
|---|---|---|
| `cpp-gateway-engineer` | Implements the C++ gateway | Shell limited to make/cmake/ctest/git read commands, no push or hard reset |
| `contracts-guardian` | Changes schemas, examples, Zod and docs together | Runs contract tests, no push |
| `qa-verifier` | Independent verification | Cannot write files; reports PASS, FAIL or NOT VERIFIED |
| `dashboard-e2e` | Drives the dashboard with Playwright MCP | Can write screenshots and tests, no push |

- Which Kiro app: IDE. Comparison with the CLI: **TO RECORD**.
- Impact on the build (what each agent caught or saved): **TO RECORD**.

## MCP

Config: `.kiro/settings/mcp.json`. Each server was started by a JSON-RPC `initialize` and `tools/list` check:
`machinaedge-sqlite` lists 3 tools, `playwright` (1.66.0-alpha) lists browser tools, `context7` (4.8.0) lists
`resolve-library-id` and `query-docs`.

| Server | Purpose |
|---|---|
| `machinaedge-sqlite` (own, `tools/mcp/sqlite_readonly.py`) | Inspect gateway telemetry, anomalies and outbox while debugging |
| `playwright` | Real-browser verification of the dashboard and demo scenarios |
| `context7` | Current documentation for libmodbus, libmosquitto, SQLite, Next.js while coding |

- Version pinning: the unpinned `context7` config only worked because an old 4.8.0 sat in the npx cache. The newest
  4.9.2 fails to install here because the developer's npm refuses packages younger than about a week
  (`ETARGET ... with a date before 11/26/2026`). Servers are pinned to versions verified to start: Playwright
  MCP 0.0.86 and Context7 4.8.0.
- Why a custom SQLite server: the published `mcp-server-sqlite` crashed with current `mcp` SDK versions
  (`'Server' object has no attribute 'list_resources'` and, when pinned to older SDKs, a pydantic import error). The
  replacement is about 70 lines and read-only by design (`mode=ro`, `PRAGMA query_only`, single SELECT/WITH).
- Verified by a JSON-RPC session: reads succeed; `DELETE`, stacked statements and a `WITH ... DELETE` are rejected and the
  row count stayed unchanged.
- What MCP made possible in practice: **TO RECORD** (Playwright and Context7 not exercised yet).

## Property-based testing

- Ten properties are defined in `design.md` (P1 to P10) and mapped to optional tasks.
- Planned: Hypothesis for backend properties, seeded randomised GoogleTest for the C++ codec, detector and outbox.
- Issues found by PBT that unit tests missed: **TO RECORD**. Do not claim any until a property test fails for a real bug.

## Powers

- No curated power matched this project's stack at the time of writing (the catalogue is cloud and SaaS focused).
- **TO RECORD**: re-check the Powers panel before submission and list any power actually installed and used.

## Implementation log

- Task 2 (simulator) implemented with tests first for the pure parts: 53 simulator tests including 3 Hypothesis
  properties (register round trips for every data type and byte/word order, signals stay physical and never overshoot).
- pymodbus 3.16 deprecated the classic datastore (`ModbusSequentialDataBlock`). The new `SimData`/`SimDevice` API was
  explored with a throwaway script before writing code: the `action` callback receives the whole register block, and
  out-of-range reads and writes return exception 2. The design (one port, unit ids 1 and 3) follows from that.
- mypy strict found the untyped `ModbusTcpServer.shutdown`. It is isolated in one typed helper instead of weakening
  the rule.
- Real-process check: with the simulator running, a Modbus client read normal values, then a `bearing_wear` injection
  moved temperature 64.8 to 92.4 C, vibration 1.99 to 10.97 mm/s and speed 1450 to 1035 rpm, and clearing it returned to
  normal.

## Limits and corrections encountered

- Supervised mode refused to write JSON Schema files with a remote `$schema` URL. Work continued in Autopilot instead of
  bypassing the restriction.
- The pinned `clang-tidy` wheel could not find the macOS SDK headers until `-isysroot` was passed (Makefile).
- The agent is not permitted to write `.kiro/settings/`, so the workspace MCP config was created by the developer
  from a template the agent prepared.
