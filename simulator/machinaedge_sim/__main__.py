"""Entry point: ``python -m machinaedge_sim``."""

import asyncio
import contextlib
import logging
import random

from aiohttp import web

from machinaedge_sim.clock import MonotonicClock
from machinaedge_sim.config import SimulatorConfig, load_config
from machinaedge_sim.control import build_app
from machinaedge_sim.modbus_server import build_server, stop_server
from machinaedge_sim.profiles import SimulatedMachine, compressor_profile, legacy_press_profile

LOGGER = logging.getLogger("machinaedge_sim")


def create_machines(seed: int | None) -> dict[str, SimulatedMachine]:
    clock = MonotonicClock()
    base = random.Random(seed)
    profiles = (compressor_profile(), legacy_press_profile())
    return {
        profile.machine_id: SimulatedMachine(profile, random.Random(base.random()), clock)
        for profile in profiles
    }


async def run(config: SimulatorConfig) -> None:
    machines = create_machines(config.seed)
    modbus = build_server(list(machines.values()), config.bind_host, config.modbus_port)
    runner = web.AppRunner(build_app(machines))
    await runner.setup()
    await web.TCPSite(runner, config.bind_host, config.control_port).start()
    LOGGER.info(
        "simulator ready: modbus=%s:%d control=%s:%d machines=%s",
        config.bind_host,
        config.modbus_port,
        config.bind_host,
        config.control_port,
        {m.profile.machine_id: m.profile.unit_id for m in machines.values()},
    )
    try:
        await modbus.serve_forever()
    finally:
        await stop_server(modbus)
        await runner.cleanup()


def main() -> None:
    config = load_config()
    logging.basicConfig(
        level=config.log_level, format="%(asctime)s %(levelname)s %(name)s %(message)s"
    )
    with contextlib.suppress(KeyboardInterrupt):
        asyncio.run(run(config))


if __name__ == "__main__":
    main()
