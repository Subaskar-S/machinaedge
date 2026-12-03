"""Modbus TCP server exposing every simulated machine as its own unit id on one port.

Holding registers (function code 3) and input registers (function code 4) both read the same block.
Writes are rejected by the data store (Illegal Data Address): a real machine's mode is not writable
through Modbus, and the gateway never writes.
"""

from collections.abc import Sequence

from pymodbus.constants import ExcCodes
from pymodbus.server import ModbusTcpServer
from pymodbus.simulator import DataType, SimData, SimDevice

from machinaedge_sim.profiles import SimulatedMachine


def _device_for(machine: SimulatedMachine) -> SimDevice:
    async def action(
        function_code: int,
        start_address: int,
        address: int,
        count: int,
        current_registers: list[int],
        set_values: list[int] | list[bool] | None,
    ) -> ExcCodes | None:
        del function_code, start_address, address, count
        if set_values is not None:
            return ExcCodes.ILLEGAL_ADDRESS
        block = machine.read_block()
        for index, word in enumerate(block[: len(current_registers)]):
            current_registers[index] = word
        return None

    return SimDevice(
        id=machine.profile.unit_id,
        simdata=[
            SimData(
                address=0,
                count=machine.block_size,
                values=0,
                datatype=DataType.REGISTERS,
                readonly=True,
            )
        ],
        action=action,
    )


async def stop_server(server: ModbusTcpServer) -> None:
    """Stop the server. pymodbus ships ``shutdown`` without type annotations."""
    await server.shutdown()  # type: ignore[no-untyped-call]


def build_server(machines: Sequence[SimulatedMachine], host: str, port: int) -> ModbusTcpServer:
    unit_ids = [m.profile.unit_id for m in machines]
    if len(set(unit_ids)) != len(unit_ids):
        raise ValueError(f"duplicate Modbus unit ids: {unit_ids}")
    return ModbusTcpServer([_device_for(m) for m in machines], address=(host, port))
