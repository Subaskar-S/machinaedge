"""Fault injected into a running stack reaches the stored history served by the API (task 13.3).

Needs the stack: `docker compose up -d --build` (or `make dev-stack`). Without it the test is
skipped, so `make integration-test` still works on a bare machine. Point it elsewhere with
MACHINAEDGE_TEST_API and MACHINAEDGE_TEST_DASHBOARD.
"""

import importlib.util
import os
import urllib.request
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
API = os.environ.get("MACHINAEDGE_TEST_API", "http://localhost:8000")
DASHBOARD = os.environ.get("MACHINAEDGE_TEST_DASHBOARD") or None


def _stack_is_up() -> bool:
    try:
        with urllib.request.urlopen(f"{API}/api/health", timeout=2):  # noqa: S310
            return True
    except OSError:
        return False


@pytest.mark.integration
@pytest.mark.skipif(not _stack_is_up(), reason=f"no MachinaEdge stack answers at {API}")
def test_injected_fault_reaches_the_api() -> None:
    spec = importlib.util.spec_from_file_location("smoke_test", ROOT / "tools" / "smoke_test.py")
    assert spec is not None
    assert spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module.run(API, DASHBOARD, "machine-01", "overheating", 90.0)
