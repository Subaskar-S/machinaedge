"""The two simulated machines. Register maps mirror docs/modbus-conventions.md and the machine
config examples in contracts/examples/valid."""

import random
from dataclasses import dataclass

from machinaedge_sim.clock import Clock
from machinaedge_sim.registers import RegisterSpec, block_size, check_layout, encode_value
from machinaedge_sim.signals import FaultProfile, MachineSignals, MetricModel

COMPRESSOR_ID = "machine-01"
LEGACY_PRESS_ID = "legacy-press-02"


@dataclass(frozen=True)
class MachineProfile:
    """Static description of a machine: identity, Modbus endpoint, register layout, physics."""

    machine_id: str
    name: str
    unit_id: int
    registers: tuple[RegisterSpec, ...]
    metrics: tuple[MetricModel, ...]
    faults: tuple[FaultProfile, ...]


class SimulatedMachine:
    """A running machine: a profile plus time-driven signals."""

    def __init__(self, profile: MachineProfile, rng: random.Random, clock: Clock) -> None:
        check_layout(list(profile.registers))
        self.profile = profile
        self.signals = MachineSignals(
            metrics=profile.metrics,
            faults={fault.name: fault for fault in profile.faults},
            rng=rng,
            clock=clock,
        )
        self._size = block_size(list(profile.registers))

    @property
    def block_size(self) -> int:
        return self._size

    def read_block(self) -> list[int]:
        """One consistent snapshot of every register, as the machine would answer a read."""
        values = self.signals.sample()
        block = [0] * self._size
        for spec in self.profile.registers:
            words = encode_value(spec, values[spec.metric])
            block[spec.address : spec.address + spec.width] = words
        return block


def _metric(
    name: str, unit: str, nominal: float, sigma: float, low: float, high: float, span: float
) -> MetricModel:
    return MetricModel(name, unit, nominal, sigma, low, high, span)


def compressor_profile() -> MachineProfile:
    """Modern-style register map: scaled uint16 holding registers at PDU addresses 0..5."""
    return MachineProfile(
        machine_id=COMPRESSOR_ID,
        name="Simulated Compressor 01",
        unit_id=1,
        registers=(
            RegisterSpec("temperature", 0, "uint16", scale=0.1),
            RegisterSpec("vibration", 1, "uint16", scale=0.01),
            RegisterSpec("pressure", 2, "uint16", scale=0.01),
            RegisterSpec("motor_speed", 3, "uint16", scale=1.0),
            RegisterSpec("current", 4, "uint16", scale=0.1),
            RegisterSpec("voltage", 5, "uint16", scale=0.1),
        ),
        metrics=(
            _metric("temperature", "celsius", 65.2, 0.4, -20.0, 150.0, 45.0),
            _metric("vibration", "mm/s", 2.1, 0.08, 0.0, 50.0, 10.0),
            _metric("pressure", "bar", 4.5, 0.05, 0.0, 20.0, 3.0),
            _metric("motor_speed", "rpm", 1450.0, 6.0, 0.0, 4000.0, 600.0),
            _metric("current", "ampere", 8.4, 0.15, 0.0, 100.0, 4.0),
            _metric("voltage", "volt", 230.0, 1.0, 0.0, 300.0, 20.0),
        ),
        faults=(
            FaultProfile(
                "bearing_wear",
                "Motor bearing damage: vibration and temperature rise, speed drops",
                {"vibration": 11.0, "temperature": 92.0, "motor_speed": 1050.0, "current": 9.6},
            ),
            FaultProfile(
                "overheating",
                "Cooling failure: temperature and current rise",
                {"temperature": 110.0, "current": 11.0},
            ),
            FaultProfile(
                "pressure_loss",
                "Leak or blocked intake: pressure falls, current rises",
                {"pressure": 2.2, "current": 10.8, "motor_speed": 1380.0},
            ),
        ),
    )


def legacy_press_profile() -> MachineProfile:
    """Legacy-style map: float32 values with little word order (CDAB) and a uint16 speed.

    The manual would print these as Modicon references 40001, 40003, 40005 and 40007, which are
    PDU addresses 0, 2, 4 and 6. See docs/modbus-conventions.md.
    """
    return MachineProfile(
        machine_id=LEGACY_PRESS_ID,
        name="Legacy hydraulic press",
        unit_id=3,
        registers=(
            RegisterSpec("temperature", 0, "float32", word_order="little"),
            RegisterSpec("pressure", 2, "float32", word_order="little"),
            RegisterSpec("vibration", 4, "float32", word_order="little"),
            RegisterSpec("motor_speed", 6, "uint16", scale=1.0),
        ),
        metrics=(
            _metric("temperature", "celsius", 58.0, 0.5, -20.0, 150.0, 45.0),
            _metric("pressure", "bar", 12.0, 0.1, 0.0, 40.0, 8.0),
            _metric("vibration", "mm/s", 1.6, 0.06, 0.0, 50.0, 10.0),
            _metric("motor_speed", "rpm", 960.0, 5.0, 0.0, 4000.0, 400.0),
        ),
        faults=(
            FaultProfile(
                "bearing_wear",
                "Bearing damage: vibration and temperature rise, speed drops",
                {"vibration": 9.0, "temperature": 86.0, "motor_speed": 700.0},
            ),
            FaultProfile(
                "overheating",
                "Hydraulic oil overheating",
                {"temperature": 105.0},
            ),
        ),
    )
