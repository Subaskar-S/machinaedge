"""Fills a running stack with a short, real history for the replay demo, then opens the dashboard.

    docker compose up -d --build
    python tools/demo.py --dashboard http://localhost:3000

Everything goes through the real simulator, gateway, broker and backend: the script only waits and
injects the same faults the dashboard's "Simulate fault" button injects. The gateway stamps samples
with the wall clock, so history cannot be created faster than time passes: the default scenario
takes about three minutes and leaves two incidents behind (a bearing fault on the press, an
overheating compressor), each cleared again. Run it again to add more history.
"""

import argparse
import sys
import time
import webbrowser
from dataclasses import dataclass

from smoke_test import SmokeFailureError, _call, _wait_for


@dataclass(frozen=True)
class Step:
    """Wait `after` seconds, then do `action` ("inject", "clear" or "none")."""

    after: float
    action: str
    machine: str = ""
    fault: str = ""


# Seconds are relative to the previous step. Total: 180 s.
SCENARIO: tuple[Step, ...] = (
    Step(60, "inject", "legacy-press-02", "bearing_wear"),
    Step(30, "clear", "legacy-press-02"),
    Step(20, "inject", "machine-01", "overheating"),
    Step(40, "clear", "machine-01"),
    Step(30, "none"),
)


def run(api: str, scale: float) -> None:
    def ready() -> bool:
        status = _call("GET", f"{api}/api/status")
        latest = _call("GET", f"{api}/api/telemetry/latest")
        return bool(status["gateway"]["state"] == "online") and len(latest["items"]) >= 2

    _wait_for("stack is up and both machines report", ready, 120.0)
    started = time.monotonic()
    for step in SCENARIO:
        time.sleep(step.after * scale)
        elapsed = time.monotonic() - started
        if step.action == "inject":
            _call(
                "POST",
                f"{api}/api/simulator/fault",
                {"machine_id": step.machine, "fault": step.fault},
            )
            print(f"{elapsed:5.0f} s  injected {step.fault} into {step.machine}")
        elif step.action == "clear":
            _call("DELETE", f"{api}/api/simulator/fault?machine_id={step.machine}")
            print(f"{elapsed:5.0f} s  cleared {step.machine}")
        else:
            print(f"{elapsed:5.0f} s  done")
    events = _call("GET", f"{api}/api/anomalies?limit=1")
    print(f"history ready, {events['count']} newest event(s) stored")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0] if __doc__ else "")
    parser.add_argument("--api", default="http://localhost:8000")
    parser.add_argument("--dashboard", default="http://localhost:3000")
    parser.add_argument(
        "--scale", type=float, default=1.0, help="Multiply all waits (0.5 = twice as fast)"
    )
    parser.add_argument("--no-open", action="store_true", help="Do not open the browser")
    arguments = parser.parse_args()
    try:
        run(arguments.api.rstrip("/"), arguments.scale)
    except SmokeFailureError as error:
        print(f"FAIL {error}", file=sys.stderr)
        return 1
    if not arguments.no_open:
        webbrowser.open(f"{arguments.dashboard.rstrip('/')}/replay")
    return 0


if __name__ == "__main__":
    sys.exit(main())
