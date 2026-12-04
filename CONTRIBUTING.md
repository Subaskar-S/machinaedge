# Contributing to MachinaEdge

Thanks for looking. This is a small project with strict habits; they are all enforced by tools, so
most of this page is "run `make check`".

## Set up

Requirements: CMake >= 3.25, Ninja, a C++20 compiler, libmodbus, libmosquitto, SQLite,
[uv](https://docs.astral.sh/uv/), Node >= 22 with pnpm. Docker is only needed for the Compose stack.

```bash
make bootstrap   # Python 3.12 venv, pnpm packages, git hooks
make check       # every gate: format, build, C++ tests, ASan, clang-tidy, ruff, mypy, pytest, vitest
```

`make help` lists the other targets. `make linux-check` builds and tests the C++ code on Ubuntu 24.04
like CI does (needs Docker). `make smoke`, `make e2e`, `make demo` and `make bench` need a running
stack (`docker compose up -d --build`).

## What the project insists on

- **One source of truth for messages.** Change `contracts/schemas/` and its examples first, then the
  code. A breaking change is a new `v2` schema file, never an edit of `v1`.
- **The gateway only reads from machines.** It never writes Modbus registers. A test greps the source.
- **Monitoring never needs the cloud or an LLM.** AI output is a proposal until a human approves it.
- **SQLite has one writer, the gateway.** Everything else opens it read-only.
- **No claim without proof.** README, docs and commit messages state only what a test or a recorded
  run shows. Put real command output in the pull request.
- Standards per language are in [`.kiro/steering/`](.kiro/steering/) (C++20 with `clang-tidy`,
  Python 3.12 with `ruff` and strict `mypy`, TypeScript `strict` with Zod at every network boundary).

## Pull requests

1. Open an issue first for anything larger than a fix.
2. Keep the change small and focused. A bug fix starts with a failing test.
3. Use [Conventional Commits](https://www.conventionalcommits.org/) (`feat:`, `fix:`, `docs:`,
   `test:`, `chore:` ...). The pre-commit hook checks the message.
4. Run `make check` and, if you touched C++, `make linux-check`. Report the real result.
5. Never commit secrets, `.env` or database files.

## Reporting problems

Bugs and ideas: GitHub issues, using the templates. Security problems: see [SECURITY.md](SECURITY.md),
not a public issue.
