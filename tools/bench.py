"""Measures the gateway running in Docker Compose (task 13.7). Nothing here is estimated.

    docker compose up -d --build
    python tools/bench.py --poll-ms 100 --duration 60 --write docs/benchmarks.md

What is measured, and how:

* samples per second: rows added to the telemetry table during the window (counted through the
  backend's /api/status), divided by the window length, for both machines together;
* p99 poll-to-commit latency: the gateway times every poll cycle from the start of the Modbus read
  to the end of the SQLite commit and logs p50, p99 and max over its last 1000 cycles
  (`poll_to_commit_latency`); this takes the worst p99 of the two machines' last reports;
* resident memory: VmRSS and the peak VmHWM of the gateway process (read from /proc);
* binary size: the Release gateway binary inside the image.

The gateway is restarted with a shorter poll interval for the run and restored afterwards.
"""

import argparse
import json
import platform
import subprocess
import sys
import time
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

from smoke_test import SmokeFailureError, _call

ROOT = Path(__file__).resolve().parents[1]
CONFIGS = ROOT / "config" / "machines"
BENCH_CONFIGS = ROOT / "data" / "bench" / "machines"
BASE = ["docker", "compose"]
BENCH = ["docker", "compose", "-f", "compose.yaml", "-f", "compose.bench.yaml"]
WARMUP_SECONDS = 10


def _run(command: list[str], check: bool = True) -> str:
    result = subprocess.run(  # noqa: S603 - fixed argument lists, no shell
        command, cwd=ROOT, capture_output=True, text=True, check=False, timeout=300
    )
    if check and result.returncode != 0:
        raise SmokeFailureError(f"{' '.join(command)} failed: {result.stderr.strip()}")
    return result.stdout


def _write_configs(poll_ms: int) -> None:
    BENCH_CONFIGS.mkdir(parents=True, exist_ok=True)
    for source in sorted(CONFIGS.glob("*.json")):
        document = json.loads(source.read_text(encoding="utf-8"))
        document["connection"]["poll_interval_ms"] = poll_ms
        (BENCH_CONFIGS / source.name).write_text(json.dumps(document, indent=2), encoding="utf-8")


def _rows(api: str) -> int:
    return int(_call("GET", f"{api}/api/status")["database"]["telemetry_rows"])


def _proc_kib(field: str) -> int:
    text = _run([*BASE, "exec", "-T", "gateway", "grep", f"^{field}:", "/proc/1/status"])
    return int(text.split()[1])


def _latency_reports(since: str) -> dict[str, dict[str, Any]]:
    """The newest `poll_to_commit_latency` line of every machine since `since`."""
    newest: dict[str, dict[str, Any]] = {}
    for line in _run([*BASE, "logs", "gateway", "--since", since, "--no-log-prefix"]).splitlines():
        if '"poll_to_commit_latency"' not in line:
            continue
        entry = json.loads(line)
        newest[entry["machine_id"]] = entry
    return newest


def measure(api: str, poll_ms: int, duration: int) -> dict[str, Any]:
    _write_configs(poll_ms)
    _run([*BENCH, "up", "-d", "--force-recreate", "--no-deps", "gateway"])
    time.sleep(WARMUP_SECONDS)
    start_rows = _rows(api)
    started_at = datetime.now(UTC)
    start = time.monotonic()
    time.sleep(duration)
    elapsed = time.monotonic() - start
    rows = _rows(api) - start_rows
    rss_kib = _proc_kib("VmRSS")
    peak_kib = _proc_kib("VmHWM")
    reports = _latency_reports(started_at.strftime("%Y-%m-%dT%H:%M:%SZ"))
    binary = int(
        _run(
            [
                *BASE,
                "exec",
                "-T",
                "gateway",
                "stat",
                "-c",
                "%s",
                "/usr/local/bin/machinaedge_gateway",
            ]
        ).strip()
    )
    machines = len(list(CONFIGS.glob("*.json")))
    return {
        "poll_ms": poll_ms,
        "machines": machines,
        "duration_s": round(elapsed, 1),
        "rows": rows,
        "samples_per_s": round(rows / elapsed, 1),
        "ideal_samples_per_s": round(machines * 1000 / poll_ms, 1),
        "latency": reports,
        "rss_mib": round(rss_kib / 1024, 1),
        "peak_rss_mib": round(peak_kib / 1024, 1),
        "binary_mib": round(binary / 1048576, 2),
    }


def render(result: dict[str, Any], environment: str) -> str:
    latency = result["latency"]
    worst = max((entry["p99_us"] for entry in latency.values()), default=None)
    median = max((entry["p50_us"] for entry in latency.values()), default=None)
    peak = max((entry["max_us"] for entry in latency.values()), default=None)

    def ms(value: int | None) -> str:
        return "no report in the window" if value is None else f"{value / 1000:.2f} ms"

    lines = [
        "# Gateway benchmark",
        "",
        f"Measured {datetime.now(UTC):%Y-%m-%d %H:%M UTC} by `tools/bench.py` on {environment}.",
        f"Gateway in Docker Compose, {result['machines']} simulated machines, each polled every "
        f"{result['poll_ms']} ms, measured over {result['duration_s']} s after a "
        f"{WARMUP_SECONDS} s warm-up. The simulator runs on the same host, so the numbers include "
        "a real Modbus TCP round trip and a real SQLite commit (`synchronous=FULL`).",
        "",
        "| Measure | Result |",
        "|---|---|",
        f"| Samples stored per second | {result['samples_per_s']} "
        f"(configured: {result['ideal_samples_per_s']}) |",
        f"| Poll-to-commit latency, p50 (worse machine) | {ms(median)} |",
        f"| Poll-to-commit latency, p99 (worse machine) | {ms(worst)} |",
        f"| Poll-to-commit latency, max (worse machine) | {ms(peak)} |",
        f"| Resident memory now / peak | {result['rss_mib']} MiB / {result['peak_rss_mib']} MiB |",
        f"| Gateway binary (Release, in the image) | {result['binary_mib']} MiB |",
        "",
        "Poll-to-commit latency is the time of one poll cycle from the start of the Modbus read to "
        "the end of the SQLite commit, over the gateway's last 1000 cycles per machine. It is not "
        "the delay until the dashboard shows the value (that adds MQTT, the backend and the "
        "browser). Reproduce with `python tools/bench.py --poll-ms "
        f"{result['poll_ms']} --duration {int(result['duration_s'])}`.",
        "",
    ]
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0] if __doc__ else "")
    parser.add_argument("--api", default="http://localhost:8000")
    parser.add_argument("--poll-ms", type=int, default=100)
    parser.add_argument("--duration", type=int, default=60, help="Measured seconds (at least 40)")
    parser.add_argument("--write", default=None, help="Write the Markdown report to this file")
    arguments = parser.parse_args()
    api = arguments.api.rstrip("/")
    try:
        environment = _run(
            [
                *BASE[:1],
                "info",
                "--format",
                "{{.OperatingSystem}}, {{.NCPU}} CPUs, {{.Architecture}}",
            ]
        ).strip()
        host = f"{platform.system()} {platform.machine()} host, Docker ({environment})"
        result = measure(api, arguments.poll_ms, arguments.duration)
    except SmokeFailureError as error:
        print(f"FAIL {error}", file=sys.stderr)
        return 1
    finally:
        _run([*BASE, "up", "-d", "--force-recreate", "--no-deps", "gateway"], check=False)
    report = render(result, host)
    print(report)
    if arguments.write:
        Path(arguments.write).write_text(report, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
