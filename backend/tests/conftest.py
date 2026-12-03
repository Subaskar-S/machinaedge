"""pytest picks the fixtures up from here; the code lives in backend_fixtures.py.

(Two directories have a conftest.py, and mypy refuses duplicate module names, so this file holds
only the re-exports and is excluded from the mypy run in pyproject.toml.)
"""

from collections.abc import Iterable
from pathlib import Path

import pytest
from backend_fixtures import gateway_db, make_client

__all__ = ["gateway_db", "make_client"]

UNIT_TEST_TIMEOUT_SECONDS = 20
HERE = Path(__file__).parent


def pytest_collection_modifyitems(items: Iterable[pytest.Item]) -> None:
    """Backend tests are in-process and quick: fail one that waits for more than 20 seconds."""
    for item in items:
        if HERE in item.path.parents:
            item.add_marker(pytest.mark.timeout(UNIT_TEST_TIMEOUT_SECONDS))
