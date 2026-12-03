"""Signal model: normal operation with bounded noise, and fault profiles that ramp the signals.

Each metric has a ``level`` that moves toward a goal at a limited slew rate. The goal is the
nominal value in normal mode and the fault target while a fault is injected. Clearing a fault, or
switching to another one, therefore moves the level smoothly instead of jumping.
"""

import math
import random
from collections.abc import Mapping, Sequence
from dataclasses import dataclass

from machinaedge_sim.clock import Clock

NOISE_SIGMAS_BOUND = 3.0
MIN_RAMP_SECONDS = 0.5
MAX_RAMP_SECONDS = 600.0


class UnknownFaultError(ValueError):
    """Raised when a fault name is not defined for the machine."""


@dataclass(frozen=True)
class MetricModel:
    """Behaviour of one measured quantity (units follow docs/data-contracts.md)."""

    name: str
    unit: str
    nominal: float
    noise_sigma: float
    physical_min: float
    physical_max: float
    #: Distance a fault may move this metric. The slew rate is fault_span / ramp_seconds.
    fault_span: float

    @property
    def normal_min(self) -> float:
        return self.nominal - NOISE_SIGMAS_BOUND * self.noise_sigma

    @property
    def normal_max(self) -> float:
        return self.nominal + NOISE_SIGMAS_BOUND * self.noise_sigma


@dataclass(frozen=True)
class FaultProfile:
    """Target values (engineering units) the affected metrics move toward."""

    name: str
    description: str
    targets: Mapping[str, float]


class MachineSignals:
    """Time-driven signal generator for one machine."""

    def __init__(
        self,
        metrics: Sequence[MetricModel],
        faults: Mapping[str, FaultProfile],
        rng: random.Random,
        clock: Clock,
        default_ramp_seconds: float = 8.0,
    ) -> None:
        self._metrics = tuple(metrics)
        self._faults = dict(faults)
        self._rng = rng
        self._clock = clock
        self._ramp_seconds = self._checked_ramp(default_ramp_seconds)
        self._levels = {m.name: m.nominal for m in self._metrics}
        self._last_time = clock.now()
        self._active: FaultProfile | None = None
        for fault in self._faults.values():
            unknown = set(fault.targets) - {m.name for m in self._metrics}
            if unknown:
                raise ValueError(f"fault {fault.name} targets unknown metrics {sorted(unknown)}")

    @property
    def metrics(self) -> tuple[MetricModel, ...]:
        return self._metrics

    @property
    def fault_names(self) -> tuple[str, ...]:
        return tuple(self._faults)

    @property
    def active_fault(self) -> str | None:
        return self._active.name if self._active else None

    def inject_fault(self, name: str, ramp_seconds: float | None = None) -> None:
        """Start moving toward fault ``name``. Replaces any active fault."""
        fault = self._faults.get(name)
        if fault is None:
            raise UnknownFaultError(f"unknown fault {name!r}; available: {sorted(self._faults)}")
        if ramp_seconds is not None:
            self._ramp_seconds = self._checked_ramp(ramp_seconds)
        self._advance()
        self._active = fault

    def clear_fault(self) -> None:
        """Return toward nominal values."""
        self._advance()
        self._active = None

    def levels(self) -> dict[str, float]:
        """Noise-free current values."""
        self._advance()
        return dict(self._levels)

    def sample(self) -> dict[str, float]:
        """Current values with bounded noise, clamped to physical limits."""
        self._advance()
        values: dict[str, float] = {}
        for metric in self._metrics:
            bound = NOISE_SIGMAS_BOUND * metric.noise_sigma
            noise = max(-bound, min(bound, self._rng.gauss(0.0, metric.noise_sigma)))
            value = self._levels[metric.name] + noise
            values[metric.name] = max(metric.physical_min, min(metric.physical_max, value))
        return values

    def _advance(self) -> None:
        now = self._clock.now()
        elapsed = max(0.0, now - self._last_time)
        self._last_time = now
        for metric in self._metrics:
            goal = self._active.targets.get(metric.name, metric.nominal) if self._active else None
            if goal is None:
                goal = metric.nominal
            max_step = metric.fault_span / self._ramp_seconds * elapsed
            delta = goal - self._levels[metric.name]
            self._levels[metric.name] += max(-max_step, min(max_step, delta))

    @staticmethod
    def _checked_ramp(ramp_seconds: float) -> float:
        if not math.isfinite(ramp_seconds) or not (
            MIN_RAMP_SECONDS <= ramp_seconds <= MAX_RAMP_SECONDS
        ):
            raise ValueError(
                f"ramp_seconds must be between {MIN_RAMP_SECONDS} and {MAX_RAMP_SECONDS}"
            )
        return ramp_seconds
