# Coding standards

Tooling is pinned in `pyproject.toml`, `pnpm-lock.yaml` and `CMakePresets.json`.
Run `make check` before reporting a task as done. Do not claim a check passed unless it ran.

## C++20 (edge/)

- One standard everywhere: C++20, no compiler extensions. Build with CMake + Ninja via presets.
- Files: `.hpp` / `.cpp`, `#pragma once`, public headers under `edge/include/machinaedge/`.
- Naming (enforced by clang-tidy): classes `PascalCase`; functions, methods, variables, parameters
  `snake_case`; private members `trailing_`; constants and enumerators `kName`; namespaces
  `lower_case`; macros `UPPER_CASE`. 4 spaces, 100 columns, `clang-format` is the authority.
- Ownership: RAII, `std::unique_ptr`, standard containers. No `new`/`delete`, no owning raw pointers.
- Errors: no ignored return values (`[[nodiscard]]`). Use `std::optional`/`std::variant` or a small
  result type at call sites that expect failure (I/O, parsing, Modbus). Exceptions only at
  startup or process boundaries. `std::expected` is not assumed available.
- Every blocking call (connect, read, MQTT, SQLite busy) has a timeout.
- No global mutable state, no magic numbers (name them), no unchecked indexing (use `.at()` or span).
- Dependency injection through constructors or interfaces so modules are unit-testable.
- Warnings are on (`-Wall -Wextra -Wpedantic -Wshadow -Wconversion ...`); CI uses `-Werror`.

## Python 3.12 (simulator/, backend/, ai/)

- Ruff (lint + format), mypy `strict`, pytest. Full type hints. PEP 8.
- Pydantic models at every trust boundary. `logging`, never `print`. Config from environment.

## TypeScript (dashboard/, contracts/ts)

- `strict`, `noUncheckedIndexedAccess`, `exactOptionalPropertyTypes`. No `any`.
- Validate every network payload with Zod before use. ESLint + Prettier.

## Git

- Conventional Commits (`feat:`, `fix:`, `docs:`, `test:`, `chore:` ...), small commits.
- Never commit secrets, `.env`, or database files. Never ignore `.kiro/`.
