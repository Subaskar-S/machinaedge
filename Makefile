.DEFAULT_GOAL := help
SHELL := /bin/bash

CPP_SOURCES := $(shell find edge -type f \( -name '*.cpp' -o -name '*.hpp' \) 2>/dev/null)
CPP_TU      := $(shell find edge/src edge/tests -type f -name '*.cpp' 2>/dev/null)
UV          := uv run --frozen
# CMake's compiler wrapper adds the macOS SDK implicitly; clang-tidy needs it spelled out.
TIDY_EXTRA  := $(shell [ "$$(uname)" = Darwin ] && echo "--extra-arg=-isysroot$$(xcrun --show-sdk-path)")

.PHONY: help bootstrap check fix sim-run smoke e2e demo bench integration-test linux-check \
        dev-stack backend-run cpp-configure cpp-build cpp-test cpp-asan cpp-format cpp-format-check cpp-tidy \
        py-lint py-format-check py-types py-test \
        ts-install ts-format-check ts-lint ts-types ts-test \
        contracts-test

help: ## List targets
	@grep -E '^[a-zA-Z_-]+:.*## ' $(MAKEFILE_LIST) | awk -F':.*## ' '{printf "  %-20s %s\n", $$1, $$2}'

bootstrap: ## Install all local tooling (Python venv, pnpm packages, git hooks)
	uv sync --frozen
	pnpm install --frozen-lockfile
	$(UV) pre-commit install --hook-type pre-commit --hook-type commit-msg

check: cpp-format-check cpp-build cpp-test cpp-asan cpp-tidy \
       py-lint py-format-check py-types py-test integration-test \
       ts-format-check ts-lint ts-types ts-test ## Run every quality gate

fix: cpp-format ## Apply automatic formatting
	$(UV) ruff check --fix .
	$(UV) ruff format .
	pnpm run format

# ---------------------------------------------------------------- Simulator
sim-run: ## Run the simulator locally (Modbus 5020, control 5021, localhost only)
	MACHINAEDGE_SIM_BIND_HOST=127.0.0.1 PYTHONPATH=simulator $(UV) python -m machinaedge_sim

dev-stack: ## Run simulator, Mosquitto, gateway and backend locally (needs make cpp-build and mosquitto)
	$(UV) python tools/dev_stack.py
backend-run: ## Run the backend locally (needs the gateway database and a broker; see .env.example)
	PYTHONPATH=backend $(UV) python -m machinaedge_backend
# ---------------------------------------------------------------- C++
cpp-configure:
	cmake --preset dev

cpp-build: cpp-configure ## Build the gateway (Debug)
	cmake --build --preset dev

cpp-test: cpp-build ## Run C++ unit tests
	ctest --preset dev

cpp-asan: ## Build and test with AddressSanitizer + UBSan
	cmake --preset asan
	cmake --build --preset asan
	ctest --preset asan

cpp-format: ## Format C++ sources in place
	$(UV) clang-format -i $(CPP_SOURCES)

cpp-format-check: ## Verify C++ formatting
	$(UV) clang-format --dry-run --Werror $(CPP_SOURCES)

cpp-tidy: cpp-configure ## Run clang-tidy on first-party translation units
	$(UV) clang-tidy -p build/dev --quiet $(TIDY_EXTRA) $(CPP_TU)

# ---------------------------------------------------------------- Python
py-lint: ## Ruff lint
	$(UV) ruff check .

py-format-check: ## Ruff format check
	$(UV) ruff format --check .

py-types: ## mypy (strict)
	$(UV) mypy

py-test: ## pytest (unit + contract tests)
	$(UV) pytest -m "not integration"

smoke: ## Fault injection end to end against a running stack (docker compose up -d --build)
	$(UV) python tools/smoke_test.py $(SMOKE_ARGS)

demo: ## Start the Compose stack, record a ~3 minute scenario through the real stack, open the replay
	docker compose up -d --build
	$(UV) python tools/demo.py $(DEMO_ARGS)

bench: ## Measure the gateway in Compose (samples/s, p99 latency, memory, binary size); needs the stack up
	$(UV) python tools/bench.py $(BENCH_ARGS)

e2e: ## Browser scenarios (normal, fault, broker outage) against a running Compose stack; see dashboard/playwright.config.ts
	cd dashboard && E2E_DOCKER=$${E2E_DOCKER:-1} pnpm exec playwright test

integration-test: cpp-test ## Real C++ client vs real simulator; C++ output vs JSON Schemas (no mocks)
	$(UV) pytest -m integration tests/integration

LINUX_CI_IMAGE := machinaedge-linux-ci:2
LINUX_CI_VOLUME := machinaedge-linux-build
linux-check: ## Build and test the C++ code on Ubuntu 24.04 (GCC 13) like CI; needs Docker. Image and build cache are reused
	@docker image inspect $(LINUX_CI_IMAGE) >/dev/null 2>&1 || docker build -q -t $(LINUX_CI_IMAGE) -f tools/linux-ci.Dockerfile tools
	docker run --rm -v "$(CURDIR)":/src:ro -v $(LINUX_CI_VOLUME):/work/build $(LINUX_CI_IMAGE) bash -lc 'set -e; \
	  rsync -a --delete --exclude /build --exclude .git --exclude node_modules --exclude .venv /src/ /work/ && cd /work && \
	  cmake --preset ci >/dev/null && cmake --build --preset ci && ctest --preset ci'
contracts-test: ## Contract tests only (Python and TypeScript)
	$(UV) pytest tests/contracts
	pnpm --filter @machinaedge/contracts test

# ---------------------------------------------------------------- TypeScript
ts-install:
	pnpm install --frozen-lockfile

ts-format-check: ## Prettier check
	pnpm run format:check

ts-lint: ## ESLint
	pnpm -r run lint

ts-types: ## tsc --noEmit
	pnpm -r run typecheck

ts-test: ## Vitest
	pnpm -r run test
