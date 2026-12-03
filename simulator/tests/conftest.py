import random

import pytest

from machinaedge_sim.clock import ManualClock
from machinaedge_sim.profiles import SimulatedMachine, compressor_profile, legacy_press_profile


@pytest.fixture
def clock() -> ManualClock:
    return ManualClock()


@pytest.fixture
def compressor(clock: ManualClock) -> SimulatedMachine:
    return SimulatedMachine(compressor_profile(), random.Random(1), clock)


@pytest.fixture
def legacy_press(clock: ManualClock) -> SimulatedMachine:
    return SimulatedMachine(legacy_press_profile(), random.Random(2), clock)
