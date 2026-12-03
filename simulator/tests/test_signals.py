import random

import pytest
from hypothesis import given, settings
from hypothesis import strategies as st

from machinaedge_sim.clock import ManualClock
from machinaedge_sim.profiles import SimulatedMachine, compressor_profile
from machinaedge_sim.signals import UnknownFaultError


def _machine(seed: int, clock: ManualClock) -> SimulatedMachine:
    return SimulatedMachine(compressor_profile(), random.Random(seed), clock)


def test_normal_mode_stays_within_noise_band(
    compressor: SimulatedMachine, clock: ManualClock
) -> None:
    for _ in range(500):
        clock.advance(1.0)
        values = compressor.signals.sample()
        for metric in compressor.signals.metrics:
            assert metric.normal_min <= values[metric.name] <= metric.normal_max


def test_same_seed_gives_identical_sequences() -> None:
    first, second = ManualClock(), ManualClock()
    a, b = _machine(7, first), _machine(7, second)
    for _ in range(20):
        first.advance(1.0)
        second.advance(1.0)
        assert a.signals.sample() == b.signals.sample()


def test_fault_ramps_toward_target_over_ramp_time(
    compressor: SimulatedMachine, clock: ManualClock
) -> None:
    compressor.signals.inject_fault("bearing_wear", ramp_seconds=10.0)
    clock.advance(5.0)
    halfway = compressor.signals.levels()["vibration"]
    clock.advance(30.0)
    final = compressor.signals.levels()["vibration"]
    assert 2.1 < halfway < 11.0
    assert final == pytest.approx(11.0)
    assert compressor.signals.active_fault == "bearing_wear"


def test_fault_changes_several_signals_together(
    compressor: SimulatedMachine, clock: ManualClock
) -> None:
    compressor.signals.inject_fault("bearing_wear", ramp_seconds=5.0)
    clock.advance(60.0)
    levels = compressor.signals.levels()
    assert levels["vibration"] > 10.0
    assert levels["temperature"] > 90.0
    assert levels["motor_speed"] < 1100.0
    assert levels["voltage"] == pytest.approx(230.0)  # untouched by this fault


def test_clearing_fault_returns_to_normal_range(
    compressor: SimulatedMachine, clock: ManualClock
) -> None:
    compressor.signals.inject_fault("overheating", ramp_seconds=5.0)
    clock.advance(60.0)
    compressor.signals.clear_fault()
    clock.advance(120.0)
    assert compressor.signals.levels()["temperature"] == pytest.approx(65.2)
    assert compressor.signals.active_fault is None


def test_unknown_fault_is_rejected(compressor: SimulatedMachine) -> None:
    with pytest.raises(UnknownFaultError):
        compressor.signals.inject_fault("meteor_strike")


@pytest.mark.parametrize("ramp", [0.0, -1.0, 0.1, 601.0, float("nan"), float("inf")])
def test_invalid_ramp_is_rejected(compressor: SimulatedMachine, ramp: float) -> None:
    with pytest.raises(ValueError, match="ramp_seconds"):
        compressor.signals.inject_fault("overheating", ramp_seconds=ramp)


def test_clock_cannot_run_backwards() -> None:
    with pytest.raises(ValueError, match="backwards"):
        ManualClock().advance(-1.0)


# Property: whatever the seed, fault, ramp and timing, samples never leave physical limits
# and noise-free levels never overshoot between nominal and the fault target.
@settings(max_examples=60, deadline=None)
@given(
    seed=st.integers(min_value=0, max_value=2**32 - 1),
    fault=st.sampled_from(["bearing_wear", "overheating", "pressure_loss"]),
    ramp=st.floats(min_value=0.5, max_value=600.0),
    steps=st.lists(st.floats(min_value=0.0, max_value=120.0), min_size=1, max_size=30),
    clear_at=st.integers(min_value=0, max_value=30),
)
def test_signals_stay_physical_and_never_overshoot(
    seed: int, fault: str, ramp: float, steps: list[float], clear_at: int
) -> None:
    clock = ManualClock()
    machine = _machine(seed, clock)
    nominal = {m.name: m.nominal for m in machine.signals.metrics}
    targets = next(f for f in compressor_profile().faults if f.name == fault).targets
    machine.signals.inject_fault(fault, ramp_seconds=ramp)
    for index, step in enumerate(steps):
        if index == clear_at:
            machine.signals.clear_fault()
        clock.advance(step)
        sample = machine.signals.sample()
        levels = machine.signals.levels()
        for metric in machine.signals.metrics:
            assert metric.physical_min <= sample[metric.name] <= metric.physical_max
            low = min(nominal[metric.name], targets.get(metric.name, nominal[metric.name]))
            high = max(nominal[metric.name], targets.get(metric.name, nominal[metric.name]))
            assert low - 1e-9 <= levels[metric.name] <= high + 1e-9
