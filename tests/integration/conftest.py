"""Fixtures for tests against the real simulator process and the real C++ probe binary."""

from collections.abc import Iterator
from pathlib import Path

import pytest
from support import SimulatorProcess, start_simulator, write_machine_configs


@pytest.fixture
def simulator() -> Iterator[SimulatorProcess]:
    running = start_simulator()
    try:
        yield running
    finally:
        running.stop()


@pytest.fixture
def config_dir(simulator: SimulatorProcess, tmp_path: Path) -> Path:
    return write_machine_configs(tmp_path / "machines", simulator)
