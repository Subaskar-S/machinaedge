## What and why

<!-- One or two sentences. Link the issue. -->

## How it was checked

<!-- Paste real command output. Do not tick what you did not run. -->

- [ ] `make check`
- [ ] `make linux-check` (only if C++ changed)
- [ ] `make smoke` / `make e2e` against the Compose stack (only if behaviour end to end changed)

## Project rules

- [ ] The gateway still only reads from machines
- [ ] A contract change edited `contracts/schemas/` and its examples first
- [ ] Monitoring still needs no cloud or LLM call
- [ ] No secrets, `.env` or database files are committed
- [ ] README and docs only claim what a test or a recorded run shows
