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

- Task 3 (codec, address conversion, config loader): 45 C++ tests. Golden register vectors in
  `contracts/vectors/register-codec.json` are generated with `struct` only and checked by both the Python simulator and
  the C++ decoder, so the two languages are proven to agree on bytes (including CDAB float32).
- Contract gap found while writing the loader: the machine-config schema accepted configs without the four metrics
  that `telemetry.v1` requires, and did not tie units to metrics or address ranges to conventions. The schema now
  enforces all three, with 5 new invalid examples whose rejection reason is asserted.
- Mutation check: four deliberate bugs (Modicon base 40000, swapped word order, AI approval check removed, zero scale
  allowed) were injected one at a time. Each made at least one test fail (6, 4, 1 and 1 failures); sources were restored
  afterwards and all 45 tests pass again. Property P1 (random registers round trip) and P2 (every Modicon reference)
  exist, but neither has failed on a real bug yet.
- clang-tidy: after the first pass, 60 warnings were triaged. Real problems were fixed (parse functions with cognitive
  complexity 34 to 54 were split, `noexcept` functions that could throw, unnamed constants). Three checks that only add
  noise were disabled in `.clang-tidy` with a reason, and test code uses a relaxed `edge/tests/.clang-tidy`.

- Task 4 (Modbus polling): 94 C++ tests plus 5 integration tests that run the C++ `machinaedge_probe` binary against the
  real Python simulator process. Before writing the transport, a throwaway C++ experiment measured libmodbus behaviour:
  connect timeout honoured (511 ms for a 500 ms limit against a blackhole address), response timeout honoured (402 ms
  for 400 ms), and an unresolvable host name is reported as ECONNREFUSED, which the error message now explains.
- A scripted in-process fake Modbus server (real sockets) reproduces exception responses, truncated frames, silence,
  dropped connections, garbage and wrong transaction ids, so every error class is tested deterministically.
- Mutation check found a weak test. Of 8 injected bugs, 7 failed a test; "merge ignores the 125-register limit" passed
  everything because my test spaced registers 25 apart and never produced a long run. The cause was a design flaw:
  the planning logic could not be tested because only six metrics exist. It was extracted into a pure function
  (`plan_reads`) with exact boundary tests (125 vs 126 words) and a randomised property test (not one of the numbered design properties). All 5 follow-up mutations
  on the planner fail a test.
- Safety guard test: reads the source tree and fails if any `modbus_write_*` function is referenced (requirement 2.6),
  and asserts the transport enum has exactly the two read function codes.
- CI failed on Linux only: `std::mt19937::result_type` is 64-bit with GCC on Linux and 32-bit on macOS, so a `-Wconversion`
  error appeared only in the GitHub run. The fix draws through `uniform_int_distribution<uint32_t>`. To avoid repeating
  this, `make linux-check` reproduces the CI build locally in Docker (Ubuntu 24.04, GCC 13.3, libmodbus 3.1.10) and passed
  94/94 before the fix was pushed.
- Test-reliability: one test asserted a connection count before the server thread had counted it (race). Fixed with a
  bounded wait; the suite then ran 5 times in a row with no failure.

- Task 5 (SQLite storage): 146 C++ tests. Property P7 (sequence numbers strictly increase across restarts and failed
  commits) runs 600 random steps over three machines; atomicity is proven by forcing a failure in the middle of a
  transaction (duplicate event id) and checking that telemetry, anomalies and outbox rows are all absent.
- Contract proof across languages: the C++ unit tests write serialised messages and a populated gateway database;
  `tests/integration/test_cpp_contract_output.py` validates every stored payload with the real JSON Schemas and reads the
  database through a separate read-only connection, exactly as the backend will. It also asserts that the outbox payload
  is byte-identical to the stored document and that the history query uses its index.
- Mutation testing found two real gaps in my first test set: removing the `AND sent_utc IS NULL` guard in `mark_sent`
  (a duplicate broker acknowledgement would overwrite the first acknowledgement time) and removing the `Z` check in the
  timestamp validator (every other check happened to reject the same inputs). Both now have a direct test. All 15
  mutations on storage, messages and text checks fail at least one test.
- `make linux-check` caught a real portability bug before CI did: CMake 3.28 on Ubuntu names the SQLite target
  `SQLite::SQLite3`, newer CMake `SQLite3::SQLite3`. A project-local alias works with both.
- A `Result<std::string, std::string>` was ambiguous, so `Result` now rejects equal value and error types at compile
  time and serialisation uses its own error struct.

- Task 6 (anomaly detection): `RollingStats`, `DiagnosisEngine`, `AnomalyDetector`; 62 new C++ tests (208 total).
  Properties P3, P4, P5 and P8 run on seeded random inputs. P8 checks the diagnosis against an oracle written
  independently of the detector (it re-derives which rule conditions are active from the sample history).
- Mutation testing on these modules (16 mutations): one real gap, no test pinned the critical limit boundary (value equal
  to `critical_high` must still be a warning); a test now does. One mutation (empty diagnosis rule) was an equivalent
  mutant because another condition already excluded such rules, so the dead guard was removed. My first mutation script
  also misreported killed mutants as survivors because "10 tests failed" contains "0 tests failed"; fixed the check.
- Design decisions in Task 6: a `suspect` value is still compared with limits (a reading far beyond a critical limit
  must not be hidden) but never enters the baseline or the z-score; a diagnosis attaches to the event that completes a
  rule and the most specific matching rule wins.
- Tasks 7 to 9 (gateway runtime, MQTT, outbox): 238 C++ tests. Real end-to-end tests (`tests/integration/test_gateway_end_to_end.py`)
  run the gateway binary against the Python simulator and a real Mosquitto broker, read the database through a separate
  read-only connection and validate every message with the JSON Schemas. One test kills the broker, lets the gateway keep
  storing, restarts the broker and checks that every stored message reaches a subscriber.
- Real bug found by that end-to-end test (2 failures in 8 runs, before the fix): the status snapshot was taken before the
  publish. If the broker connection completed in between, a retained `reconnecting` status stayed on the broker for one
  interval. Fix: build and publish the status only from a snapshot taken while connected, and announce a (re)connection
  at once. A unit test for it fails when the fix is reverted, and 8 of 8 later end-to-end runs passed.
- Real gap found by reading the design against the code: `Storage::commit` needed a sample, so `stale_data` and
  `communication_loss` events (which have no sample) could not be stored. Added `Storage::commit_events`.
- Mutation testing on the new modules (11 mutations): three survived at first (the result of `mark_sent` ignored, link-event
  storage failure not logged, a prune cutoff in the future). Each now has a test; all 11 are killed.
- One flaky test of my own: it asserted a backlog count that the dispatcher could already have drained. Removed the
  assertion (the field is covered by its own serialiser test) and ran the file 12 times without failure.
- `make linux-check` now builds a dependency image once and keeps the build directory in a named Docker volume: the first
  run took 81 s, the next run 7 s and downloaded nothing.
- Task 10 (backend): 128 backend unit tests, 2 end-to-end tests with the real chain (simulator, gateway, Mosquitto,
  backend, a real WebSocket client). Findings:
  - A cross-check between the JSON Schemas and the Pydantic models (every shared example mutated 723 ways in total, both must agree)
    found that the first models accepted `"diagnosis": null` and a missing `schema_version`. Both now match the schemas.
  - FastAPI's default response filtering writes absent optional fields as `null`, which `telemetry.v1` forbids, so
    responses are serialised by one function (`to_wire`) and a test validates real responses against the schemas.
  - The first mutation run appeared to hang: a mutant made a WebSocket test wait forever, and the test had no timeout. Added
    `pytest-timeout` (20 s for backend tests, 120 s default). A second false result came from stale bytecode: two mutants
    of equal source length written in the same second reused the old `.pyc`. Mutations now run in a temporary copy with
    `PYTHONDONTWRITEBYTECODE=1` and finish in about 45 s.
  - 27 backend mutations: 25 killed. The 2 survivors are equivalent (SQLite already returns equal timestamps in row order,
    and `query_only` is a second layer behind `mode=ro`). Two real test gaps found and closed: a cursor on an exactly full last
    page, and the MQTT reconnect back-off.
  - The end-to-end run exposed a gateway bug: the first status, sent when the broker connected, said every machine was
    `disconnected` because the first poll had not finished, and the next status came five seconds later. A change of any
    link or storage state is now published at once (a unit test fails when that is reverted).
- Task 11 (dashboard): 146 Vitest tests, strict TypeScript and ESLint. Design plan made first, as the `frontend-design` skill
  asks (ISA-18.2 style: colour only for abnormal values, severity also by shape). Skills read before installing:
  `frontend-design`, `shadcn`, `web-design-guidelines` (the last is installed, its audit has not been run yet).
  Findings:
  - Looking at the first screenshot showed 6 "High" events per minute in normal operation. Measured: 21 false
    "unusual reading" events in 7 minutes (z 3.0 to 3.6), because a 60-sample baseline underestimates the spread. The
    simulator noise is bounded at 3 sigma, so the shipped z-score threshold is now 5: 0 events in 9 minutes (1102 samples), and
    tests show 3 would raise more than 100 on 60000 samples while an 8 sigma step is still found.
  - Responses of the real backend are exported as fixtures and parsed by Zod; a backend test compares them byte for byte, and
    it caught Prettier rewriting them (they are now in `.prettierignore`).
  - Charts and sparklines had a floor added on their scale after the screenshot showed 0.3 % noise filling the whole box.
  - shadcn's template pulled in an extra `cn` npm package; replaced by a 4-line helper on `clsx` and `tailwind-merge`.
- Tasks 12 and 13 (replay, Docker, tests against the real stack): the `dashboard-e2e` agent drove the running stack through
  the Playwright MCP server on desktop and 390 px widths and found defects that unit tests could not:
  - replay flags of events a few seconds apart overlapped and only the top one could be clicked (now merged into clusters);
  - the replay page and the Trend card overflowed sideways on a phone, and the slider read out a raw epoch number;
  - **with the Docker stack and the broker stopped, the dashboard reported "Gateway: Fault, Silent" although the gateway was
    storing normally**, because its status travels over MQTT. The backend now reads the outbox backlog from the database.
    A second browser run found that for six seconds the node still read "Catching up"; fixed with a unit test.
- Building the Docker images for the first time found that the dashboard ignored every `NEXT_PUBLIC_*` build value: Next.js
  only replaces the full `process.env.NAME` form in browser code. Found by running the dashboard behind Caddy and reading the
  console (CORS error against `localhost:8000`); fixed with a guard test.
- The new CI `stack` job ran the Compose stack and the Playwright scenarios on GitHub: it exposed a test that clicked
  "Pause" after a 30x replay had already reached the end of its range. Fixed by replaying at real speed.
- `docs/benchmarks.md` holds measured numbers only. To get a latency figure the gateway gained a `LatencyWindow` and logs
  `poll_to_commit_latency`.
- Dependabot, added for repo hygiene, opened 16 pull requests at once, mostly major upgrades of pinned toolchains (Python 3.15,
  Ubuntu 25.10, TypeScript 7). They were closed and the configuration now allows grouped minor and patch updates only.
- Task 14.5 (AI explanation): unit tests used a fake model, so the first run against real Gemini through the Compose stack
  and the browser (`dashboard-e2e` agent) found what they could not:
  - the browser client aborted after 8 s while the model needs 4 to 9 s, so the explain call now has its own 45 s timeout;
  - the 10 s backend timeout was too tight (some real calls took longer): now 20 s, with one retry on a 5xx answer;
  - a rejected model answer left no trace in the log: the backend now logs the error type and the model's finish reason;
  - after four quick calls the provider answered HTTP 429 (the key's own quota). The backend had called that "unreachable"; it
    now reports `rate_limited`, and `.env.example` says to keep `MACHINAEDGE_AI_RATE_PER_MINUTE` at or below the key's quota.
  - Property tests P11 and P12 (Hypothesis, any model reply) were checked by mutation: removing the summary length limit made
    P11 fail.
  - Open observation: one click on "Explain this event" showed nothing at first in a browser snapshot; not reproduced.
- Still **TO RECORD**: Kiro CLI/Web/Crew use, the spec versus vibe comparison, what each hook caught over the whole build.

## Limits and corrections encountered

- Supervised mode refused to write JSON Schema files with a remote `$schema` URL. Work continued in Autopilot instead of
  bypassing the restriction.
- The pinned `clang-tidy` wheel could not find the macOS SDK headers until `-isysroot` was passed (Makefile).
- The agent is not permitted to write `.kiro/settings/`, so the workspace MCP config was created by the developer
  from a template the agent prepared.
