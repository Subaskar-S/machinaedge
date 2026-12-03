"""End to end: the real C++ Modbus client (machinaedge_probe) against the real Python simulator.

Nothing is mocked: a simulator process serves Modbus TCP, and the C++ binary connects over a socket.
"""

import json
import time
from pathlib import Path

import pytest
from support import ProbeRun, SimulatorProcess, run_probe

pytestmark = pytest.mark.integration

MACHINES = {"machine-01", "legacy-press-02"}


def _latest(run: ProbeRun, machine_id: str) -> dict[str, float]:
    records = [r for r in run.records if r["machine_id"] == machine_id and r["ok"]]
    assert records, f"no successful sample for {machine_id}: {run.records}"
    return {name: m["value"] for name, m in records[-1]["metrics"].items()}


def test_both_machines_are_read_with_correct_engineering_values(
    simulator: SimulatorProcess, config_dir: Path
) -> None:
    run = run_probe(config_dir, count=3)
    assert run.exit_code == 0, run.stderr
    assert {r["machine_id"] for r in run.records} == MACHINES
    assert all(r["ok"] for r in run.records)

    compressor = _latest(run, "machine-01")
    assert compressor["temperature"] == pytest.approx(65.2, abs=2.0)
    assert compressor["vibration"] == pytest.approx(2.1, abs=0.5)
    assert compressor["pressure"] == pytest.approx(4.5, abs=0.3)
    assert compressor["motor_speed"] == pytest.approx(1450, abs=30)
    assert compressor["current"] == pytest.approx(8.4, abs=0.8)
    assert compressor["voltage"] == pytest.approx(230.0, abs=5.0)

    # Different unit id, Modicon addresses, float32 and little word order, on the same port.
    legacy = _latest(run, "legacy-press-02")
    assert legacy["temperature"] == pytest.approx(58.0, abs=3.0)
    assert legacy["pressure"] == pytest.approx(12.0, abs=0.7)
    assert legacy["vibration"] == pytest.approx(1.6, abs=0.4)
    assert legacy["motor_speed"] == pytest.approx(960, abs=25)


def test_samples_carry_units_quality_and_utc_timestamps(
    simulator: SimulatorProcess, config_dir: Path
) -> None:
    run = run_probe(config_dir)
    for record in run.records:
        assert record["timestamp"].endswith("Z")
        assert "T" in record["timestamp"]
        assert record["state"] == "connected"
        for metric in record["metrics"].values():
            assert metric["quality"] == "good"
    first = next(r for r in run.records if r["machine_id"] == "machine-01")
    assert first["metrics"]["temperature"]["unit"] == "celsius"
    assert first["metrics"]["vibration"]["unit"] == "mm/s"


def test_injected_fault_is_visible_through_the_modbus_pipeline(
    simulator: SimulatorProcess, config_dir: Path
) -> None:
    simulator.control(
        "POST", "/machines/machine-01/fault", {"fault": "bearing_wear", "ramp_seconds": 1}
    )
    time.sleep(1.6)
    run = run_probe(config_dir, count=2)
    assert run.exit_code == 0, run.stderr
    faulty = _latest(run, "machine-01")
    assert faulty["vibration"] > 9.0
    assert faulty["temperature"] > 85.0
    assert faulty["motor_speed"] < 1150
    # The other machine is unaffected.
    assert _latest(run, "legacy-press-02")["vibration"] < 3.0

    simulator.control("DELETE", "/machines/machine-01/fault")
    time.sleep(8.0)
    recovered = _latest(run_probe(config_dir), "machine-01")
    assert recovered["vibration"] < 3.0


def test_stopped_simulator_gives_no_samples_and_a_clear_error(
    simulator: SimulatorProcess, config_dir: Path
) -> None:
    assert run_probe(config_dir).exit_code == 0
    simulator.stop()
    run = run_probe(config_dir, count=3, interval_ms=50)
    assert run.exit_code == 1
    assert run.records, "the probe must report every failed poll"
    assert not any(r["ok"] for r in run.records)  # a failed read never yields a sample
    failure = run.records[-1]
    assert failure["error"]["kind"] == "connect_failed"
    assert failure["consecutive_failures"] == 3
    assert failure["state"] in {"degraded", "disconnected"}
    assert failure["next_delay_ms"] > 0


def test_unknown_unit_id_does_not_return_data_from_another_machine(
    simulator: SimulatorProcess, config_dir: Path
) -> None:
    directory = config_dir
    target = directory / "machine-01.json"
    document = json.loads(target.read_text(encoding="utf-8"))
    document["connection"]["unit_id"] = 55  # the simulator serves only units 1 and 3
    target.write_text(json.dumps(document), encoding="utf-8")
    run = run_probe(directory, count=1)
    broken = next(r for r in run.records if r["machine_id"] == "machine-01")
    assert broken["ok"] is False
    assert run.exit_code == 1
