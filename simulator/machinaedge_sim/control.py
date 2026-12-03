"""HTTP control interface for fault injection (internal network only, never published).

GET    /health
GET    /machines                          -> mode and current noise-free values of every machine
POST   /machines/{machine_id}/fault       {"fault": "bearing_wear", "ramp_seconds": 8}
DELETE /machines/{machine_id}/fault
"""

import math
from collections.abc import Mapping
from typing import Any

from aiohttp import web

from machinaedge_sim.profiles import SimulatedMachine
from machinaedge_sim.signals import UnknownFaultError

MACHINES_KEY: web.AppKey[Mapping[str, SimulatedMachine]] = web.AppKey("machines")


def _error(status: int, code: str, message: str) -> web.Response:
    return web.json_response(
        {"schema_version": "1.0", "error": {"code": code, "message": message}}, status=status
    )


def _describe(machine: SimulatedMachine) -> dict[str, Any]:
    signals = machine.signals
    return {
        "machine_id": machine.profile.machine_id,
        "name": machine.profile.name,
        "unit_id": machine.profile.unit_id,
        "mode": signals.active_fault or "normal",
        "available_faults": list(signals.fault_names),
        "values": {k: round(v, 3) for k, v in signals.levels().items()},
    }


def _find(request: web.Request) -> SimulatedMachine | None:
    return request.app[MACHINES_KEY].get(request.match_info["machine_id"])


async def health(_request: web.Request) -> web.Response:
    return web.json_response({"status": "ok"})


async def list_machines(request: web.Request) -> web.Response:
    return web.json_response(
        {"machines": [_describe(machine) for machine in request.app[MACHINES_KEY].values()]}
    )


async def inject_fault(request: web.Request) -> web.Response:
    machine = _find(request)
    if machine is None:
        return _error(404, "unknown_machine", "no such machine")
    try:
        body = await request.json()
    except ValueError:
        return _error(400, "invalid_json", "request body must be JSON")
    if not isinstance(body, dict) or not isinstance(body.get("fault"), str):
        return _error(422, "invalid_request", "'fault' (string) is required")
    ramp = body.get("ramp_seconds")
    if ramp is not None and (
        isinstance(ramp, bool) or not isinstance(ramp, int | float) or not math.isfinite(ramp)
    ):
        return _error(422, "invalid_request", "'ramp_seconds' must be a finite number")
    try:
        machine.signals.inject_fault(body["fault"], None if ramp is None else float(ramp))
    except UnknownFaultError as exc:
        return _error(422, "unknown_fault", str(exc))
    except ValueError as exc:
        return _error(422, "invalid_request", str(exc))
    return web.json_response(_describe(machine))


async def clear_fault(request: web.Request) -> web.Response:
    machine = _find(request)
    if machine is None:
        return _error(404, "unknown_machine", "no such machine")
    machine.signals.clear_fault()
    return web.json_response(_describe(machine))


def build_app(machines: Mapping[str, SimulatedMachine]) -> web.Application:
    app = web.Application()
    app[MACHINES_KEY] = machines
    app.add_routes(
        [
            web.get("/health", health),
            web.get("/machines", list_machines),
            web.post("/machines/{machine_id}/fault", inject_fault),
            web.delete("/machines/{machine_id}/fault", clear_fault),
        ]
    )
    return app
