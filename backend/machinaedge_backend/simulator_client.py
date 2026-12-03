"""Proxy to the simulator control interface (port 5021, internal network only).

This is the only write path of the backend and it only reaches the *simulated* machine. Inputs are
validated before they are put into a URL, and the simulator's own errors are translated into the
backend's ``error-response`` codes.
"""

from typing import Any
from urllib.parse import quote

import httpx

from machinaedge_backend.errors import ApiError
from machinaedge_backend.models import FaultRequest, SimulatorMachine

REQUEST_TIMEOUT_SECONDS = 3.0
HTTP_NOT_FOUND = 404
HTTP_CLIENT_ERROR = 400


class SimulatorClient:
    def __init__(self, base_url: str, transport: httpx.AsyncBaseTransport | None = None) -> None:
        self._client = httpx.AsyncClient(
            base_url=base_url, timeout=REQUEST_TIMEOUT_SECONDS, transport=transport
        )

    async def close(self) -> None:
        await self._client.aclose()

    async def machines(self) -> list[SimulatorMachine]:
        body = await self._call("GET", "/machines")
        try:
            return [
                SimulatorMachine(
                    machine_id=item["machine_id"],
                    name=item["name"],
                    mode=item["mode"],
                    available_faults=list(item["available_faults"]),
                )
                for item in body["machines"]
            ]
        except (KeyError, TypeError, ValueError) as error:
            raise ApiError(502, "simulator_bad_response", "unexpected simulator reply") from error

    async def inject(self, request: FaultRequest) -> SimulatorMachine:
        payload: dict[str, Any] = {"fault": request.fault}
        if request.ramp_seconds is not None:
            payload["ramp_seconds"] = request.ramp_seconds
        body = await self._call(
            "POST", f"/machines/{quote(request.machine_id, safe='')}/fault", payload
        )
        return self._machine(body)

    async def clear(self, machine_id: str) -> SimulatorMachine:
        body = await self._call("DELETE", f"/machines/{quote(machine_id, safe='')}/fault")
        return self._machine(body)

    @staticmethod
    def _machine(body: dict[str, Any]) -> SimulatorMachine:
        try:
            return SimulatorMachine(
                machine_id=body["machine_id"],
                name=body["name"],
                mode=body["mode"],
                available_faults=list(body["available_faults"]),
            )
        except (KeyError, TypeError, ValueError) as error:
            raise ApiError(502, "simulator_bad_response", "unexpected simulator reply") from error

    async def _call(
        self, method: str, path: str, payload: dict[str, Any] | None = None
    ) -> dict[str, Any]:
        try:
            response = await self._client.request(method, path, json=payload)
        except httpx.HTTPError as error:
            raise ApiError(
                502, "simulator_unavailable", "the simulator control interface is not reachable"
            ) from error
        try:
            body = response.json()
        except ValueError:
            body = None
        if response.status_code >= HTTP_CLIENT_ERROR:
            raise _translate(response.status_code, body)
        if not isinstance(body, dict):
            raise ApiError(502, "simulator_bad_response", "unexpected simulator reply")
        return body


def _translate(status: int, body: object) -> ApiError:
    code, message = "simulator_rejected", "the simulator rejected the request"
    if isinstance(body, dict) and isinstance(body.get("error"), dict):
        code = str(body["error"].get("code") or code)
        message = str(body["error"].get("message") or message)
    if status == HTTP_NOT_FOUND:
        return ApiError(404, "unknown_machine", message)
    if status < 500:
        return ApiError(422, code, message)
    return ApiError(502, "simulator_error", "the simulator failed to handle the request")
