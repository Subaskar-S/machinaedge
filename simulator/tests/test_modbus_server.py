import asyncio
import logging
import random
import socket
import struct
from collections.abc import AsyncIterator

import pytest
import pytest_asyncio
from pymodbus.client import AsyncModbusTcpClient

from machinaedge_sim.clock import ManualClock
from machinaedge_sim.modbus_server import build_server, stop_server
from machinaedge_sim.profiles import SimulatedMachine, compressor_profile, legacy_press_profile


def _free_port() -> int:
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


@pytest_asyncio.fixture
async def stack() -> AsyncIterator[
    tuple[AsyncModbusTcpClient, ManualClock, dict[str, SimulatedMachine]]
]:
    logging.getLogger("pymodbus").setLevel(logging.CRITICAL)
    clock = ManualClock()
    machines = {
        "machine-01": SimulatedMachine(compressor_profile(), random.Random(1), clock),
        "legacy-press-02": SimulatedMachine(legacy_press_profile(), random.Random(2), clock),
    }
    port = _free_port()
    server = build_server(list(machines.values()), "127.0.0.1", port)
    task = asyncio.create_task(server.serve_forever())
    await asyncio.sleep(0.2)
    client = AsyncModbusTcpClient("127.0.0.1", port=port, timeout=2)
    assert await client.connect()
    try:
        yield client, clock, machines
    finally:
        client.close()
        await stop_server(server)
        task.cancel()


async def test_compressor_registers_decode_to_nominal_values(stack) -> None:  # type: ignore[no-untyped-def]
    client, _, _ = stack
    response = await client.read_holding_registers(0, count=6, device_id=1)
    assert not response.isError()
    temperature, vibration, pressure, rpm, current, voltage = response.registers
    assert temperature * 0.1 == pytest.approx(65.2, abs=1.5)
    assert vibration * 0.01 == pytest.approx(2.1, abs=0.4)
    assert pressure * 0.01 == pytest.approx(4.5, abs=0.3)
    assert rpm == pytest.approx(1450, abs=25)
    assert current * 0.1 == pytest.approx(8.4, abs=0.6)
    assert voltage * 0.1 == pytest.approx(230.0, abs=4)


async def test_input_registers_serve_the_same_block(stack) -> None:  # type: ignore[no-untyped-def]
    client, _, _ = stack
    response = await client.read_input_registers(3, count=1, device_id=1)
    assert not response.isError()
    assert response.registers[0] == pytest.approx(1450, abs=25)


async def test_legacy_machine_float32_little_word_order_on_the_same_port(stack) -> None:  # type: ignore[no-untyped-def]
    client, _, _ = stack
    response = await client.read_holding_registers(0, count=7, device_id=3)
    assert not response.isError()
    registers = response.registers

    def float_from_cdab(low_word: int, high_word: int) -> float:
        # Reference decoding, written independently of machinaedge_sim.registers.
        return float(struct.unpack(">f", struct.pack(">HH", high_word, low_word))[0])

    assert float_from_cdab(registers[0], registers[1]) == pytest.approx(58.0, abs=2.5)
    assert float_from_cdab(registers[2], registers[3]) == pytest.approx(12.0, abs=0.6)
    assert float_from_cdab(registers[4], registers[5]) == pytest.approx(1.6, abs=0.3)
    assert registers[6] == pytest.approx(960, abs=20)


async def test_fault_is_visible_through_modbus(stack) -> None:  # type: ignore[no-untyped-def]
    client, clock, machines = stack
    machines["machine-01"].signals.inject_fault("bearing_wear", ramp_seconds=5.0)
    clock.advance(30.0)
    response = await client.read_holding_registers(0, count=4, device_id=1)
    assert response.registers[0] * 0.1 > 88.0  # temperature
    assert response.registers[1] * 0.01 > 10.0  # vibration
    assert response.registers[3] < 1150  # motor speed


async def test_other_machine_is_unaffected_by_a_fault(stack) -> None:  # type: ignore[no-untyped-def]
    client, clock, machines = stack
    machines["machine-01"].signals.inject_fault("overheating", ramp_seconds=5.0)
    clock.advance(30.0)
    response = await client.read_holding_registers(6, count=1, device_id=3)
    assert response.registers[0] == pytest.approx(960, abs=20)


async def test_reading_past_the_register_block_returns_illegal_address(stack) -> None:  # type: ignore[no-untyped-def]
    client, _, _ = stack
    response = await client.read_holding_registers(5, count=3, device_id=1)
    assert response.isError()
    assert response.exception_code == 2


async def test_writes_are_rejected_and_do_not_change_state(stack) -> None:  # type: ignore[no-untyped-def]
    client, _, _ = stack
    before = (await client.read_holding_registers(3, count=1, device_id=1)).registers[0]
    response = await client.write_register(3, 9999, device_id=1)
    assert response.isError()
    after = (await client.read_holding_registers(3, count=1, device_id=1)).registers[0]
    assert abs(after - before) < 50


def test_duplicate_unit_ids_are_rejected() -> None:
    clock = ManualClock()
    machines = [
        SimulatedMachine(compressor_profile(), random.Random(1), clock),
        SimulatedMachine(compressor_profile(), random.Random(2), clock),
    ]
    with pytest.raises(ValueError, match="duplicate Modbus unit ids"):
        build_server(machines, "127.0.0.1", 1)
