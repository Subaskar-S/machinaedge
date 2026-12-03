"""End-to-end smoke test of a running MachinaEdge stack (Docker Compose or `make dev-stack`).

    docker compose up -d --build
    python tools/smoke_test.py                       # API on http://localhost:8000
    python tools/smoke_test.py --api http://localhost:8000 --dashboard http://localhost:3000

It uses only the public API, like the dashboard does:

1. the gateway reports itself online and both machines send telemetry,
2. a fault is injected into the simulator,
3. an anomaly of that machine, newer than the injection, appears in the stored history,
4. the fault is cleared again and the dashboard pages answer.

Exit code 0 means every step passed. Nothing is mocked.
"""

import argparse
import json
import sys
import time
import urllib.error
import urllib.request
from collections.abc import Callable
from datetime import UTC, datetime
from typing import Any

POLL_SECONDS = 1.0
REQUEST_TIMEOUT_SECONDS = 5.0


class SmokeFailureError(Exception):
    """A step did not reach its expected state."""


def _call(method: str, url: str, body: dict[str, Any] | None = None) -> Any:
    data = None if body is None else json.dumps(body).encode()
    request = urllib.request.Request(  # noqa: S310 - the URL is given by the operator
        url, data=data, method=method, headers={"Content-Type": "application/json"}
    )
    try:
        with urllib.request.urlopen(request, timeout=REQUEST_TIMEOUT_SECONDS) as response:  # noqa: S310
            text = response.read().decode()
    except (urllib.error.URLError, TimeoutError) as error:
        raise SmokeFailureError(f"{method} {url} failed: {error}") from error
    return json.loads(text) if text and text.lstrip().startswith(("{", "[")) else text


def _wait_for(description: str, check: Callable[[], bool], timeout: float) -> None:
    deadline = time.monotonic() + timeout
    last_error = ""
    while time.monotonic() < deadline:
        try:
            if check():
                print(f"ok   {description}")
                return
        except SmokeFailureError as error:
            last_error = str(error)
        time.sleep(POLL_SECONDS)
    raise SmokeFailureError(f"timed out ({timeout:.0f} s): {description} {last_error}".strip())


def run(api: str, dashboard: str | None, machine: str, fault: str, timeout: float) -> None:
    def gateway_online() -> bool:
        status = _call("GET", f"{api}/api/status")
        return bool(status["gateway"]["state"] == "online")

    _wait_for("gateway is online", gateway_online, timeout)

    def machines_reporting() -> bool:
        latest = _call("GET", f"{api}/api/telemetry/latest")
        return len(latest["items"]) >= 2

    _wait_for("both machines send telemetry", machines_reporting, timeout)

    injected_at = datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"
    _call("POST", f"{api}/api/simulator/fault", {"machine_id": machine, "fault": fault})
    print(f"ok   injected {fault} into {machine}")
    try:

        def anomaly_arrived() -> bool:
            result = _call(
                "GET", f"{api}/api/anomalies?machine_id={machine}&from={injected_at}&limit=5"
            )
            return int(result["count"]) > 0

        _wait_for("an anomaly of that machine is stored and served", anomaly_arrived, timeout)
    finally:
        _call("DELETE", f"{api}/api/simulator/fault?machine_id={machine}")
        print(f"ok   cleared the fault of {machine}")

    if dashboard is not None:
        for path in ("/", "/replay"):
            page = _call("GET", f"{dashboard}{path}")
            if "MachinaEdge" not in str(page):
                raise SmokeFailureError(f"dashboard {path} does not look like MachinaEdge")
            print(f"ok   dashboard {path} answers")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0] if __doc__ else "")
    parser.add_argument("--api", default="http://localhost:8000")
    parser.add_argument("--dashboard", default=None, help="Dashboard URL; skipped when omitted")
    parser.add_argument("--machine", default="machine-01")
    parser.add_argument("--fault", default="overheating")
    parser.add_argument("--timeout", type=float, default=90.0, help="Seconds per step")
    arguments = parser.parse_args()
    try:
        run(
            arguments.api.rstrip("/"),
            arguments.dashboard.rstrip("/") if arguments.dashboard else None,
            arguments.machine,
            arguments.fault,
            arguments.timeout,
        )
    except SmokeFailureError as error:
        print(f"FAIL {error}", file=sys.stderr)
        return 1
    print("smoke test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
