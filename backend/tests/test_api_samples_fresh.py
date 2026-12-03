"""The dashboard's fixtures must be what the backend answers today.

``tools/export_api_samples.py`` writes real backend responses to ``dashboard/tests/fixtures/api``;
the dashboard's Zod tests parse them. If a backend response changes and the fixtures are not
regenerated, this test fails, so the dashboard can never be tested against an outdated API.
"""

import importlib.util
from pathlib import Path
from types import ModuleType

ROOT = Path(__file__).resolve().parents[2]


def _tool() -> ModuleType:
    spec = importlib.util.spec_from_file_location(
        "export_api_samples", ROOT / "tools" / "export_api_samples.py"
    )
    assert spec is not None
    assert spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_the_committed_fixtures_match_what_the_backend_answers() -> None:
    tool = _tool()
    samples = tool.build()
    assert len(samples) >= 10
    for name, document in samples.items():
        path = tool.OUTPUT / f"{name}.json"
        assert path.exists(), f"{path.name} is missing: run tools/export_api_samples.py"
        assert path.read_text(encoding="utf-8") == tool.render(document), (
            f"{path.name} is out of date: run uv run python tools/export_api_samples.py"
        )
