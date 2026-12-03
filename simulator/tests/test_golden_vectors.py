"""The simulator encoder must reproduce the shared golden vectors.

The C++ gateway decodes the same file, so both sides agree on the bytes.
"""

import json
from pathlib import Path
from typing import Any

import pytest

from machinaedge_sim.registers import RegisterSpec, decode_value, encode_value

VECTORS_PATH = Path(__file__).resolve().parents[2] / "contracts" / "vectors" / "register-codec.json"
VECTORS: list[dict[str, Any]] = json.loads(VECTORS_PATH.read_text(encoding="utf-8"))["vectors"]


def _spec(vector: dict[str, Any]) -> RegisterSpec:
    return RegisterSpec(
        "x",
        0,
        vector["data_type"],
        vector["scale"],
        vector["offset"],
        vector["word_order"],
        vector["byte_order"],
    )


@pytest.mark.parametrize("vector", VECTORS, ids=lambda v: v["name"])
def test_encoder_reproduces_vector(vector: dict[str, Any]) -> None:
    assert encode_value(_spec(vector), vector["value"]) == vector["registers"]


@pytest.mark.parametrize("vector", VECTORS, ids=lambda v: v["name"])
def test_decoder_reads_vector(vector: dict[str, Any]) -> None:
    assert decode_value(_spec(vector), vector["registers"]) == pytest.approx(
        vector["value"], rel=1e-6, abs=1e-9
    )
