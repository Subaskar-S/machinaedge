"""Encoding of engineering values into 16-bit Modbus registers (and back, for tests).

Conventions follow docs/modbus-conventions.md:
``raw = (value - offset) / scale``. 32-bit values span two registers ordered by ``word_order``
("big" = high word at the lower address, "little" = low word first). ``byte_order`` "little" swaps
the two bytes inside every register, as some non-conforming devices do.
"""

import math
import struct
from dataclasses import dataclass
from typing import Literal

DataType = Literal["uint16", "int16", "uint32", "int32", "float32"]
Order = Literal["big", "little"]

REGISTER_COUNT: dict[DataType, int] = {
    "uint16": 1,
    "int16": 1,
    "uint32": 2,
    "int32": 2,
    "float32": 2,
}
_INTEGER_LIMITS: dict[str, tuple[int, int]] = {
    "uint16": (0, 0xFFFF),
    "int16": (-0x8000, 0x7FFF),
    "uint32": (0, 0xFFFFFFFF),
    "int32": (-0x80000000, 0x7FFFFFFF),
}


class EncodingError(ValueError):
    """The value cannot be represented in the requested register layout."""


@dataclass(frozen=True)
class RegisterSpec:
    """Where and how one metric is stored in a machine's register block."""

    metric: str
    address: int  # zero-based PDU address, as sent on the wire
    data_type: DataType
    scale: float = 1.0
    offset: float = 0.0
    word_order: Order = "big"
    byte_order: Order = "big"

    def __post_init__(self) -> None:
        if self.address < 0:
            raise ValueError("address must be >= 0")
        if self.scale == 0 or not math.isfinite(self.scale):
            raise ValueError("scale must be finite and non-zero")

    @property
    def width(self) -> int:
        return REGISTER_COUNT[self.data_type]


def _swap_bytes(word: int) -> int:
    return ((word & 0xFF) << 8) | (word >> 8)


def encode_value(spec: RegisterSpec, value: float) -> list[int]:
    """Return the registers for ``value``. Integer types saturate, mirroring real devices."""
    if not math.isfinite(value):
        raise EncodingError(f"{spec.metric}: value must be finite")
    if spec.data_type == "float32":
        raw_bytes = struct.pack(">f", _to_raw(spec, value))
        words = [int.from_bytes(raw_bytes[0:2], "big"), int.from_bytes(raw_bytes[2:4], "big")]
    else:
        low, high = _INTEGER_LIMITS[spec.data_type]
        raw = max(low, min(high, round(_to_raw(spec, value))))
        unsigned = raw & ((1 << (16 * spec.width)) - 1)
        words = [(unsigned >> (16 * i)) & 0xFFFF for i in reversed(range(spec.width))]
    if spec.width == 2 and spec.word_order == "little":
        words.reverse()
    if spec.byte_order == "little":
        words = [_swap_bytes(w) for w in words]
    return words


def decode_value(spec: RegisterSpec, words: list[int]) -> float:
    """Inverse of :func:`encode_value`. Used by tests as the reference decoder."""
    if len(words) != spec.width:
        raise EncodingError(f"{spec.metric}: expected {spec.width} registers, got {len(words)}")
    if any(not 0 <= w <= 0xFFFF for w in words):
        raise EncodingError(f"{spec.metric}: registers must be 16-bit unsigned")
    ordered = [_swap_bytes(w) for w in words] if spec.byte_order == "little" else list(words)
    if spec.width == 2 and spec.word_order == "little":
        ordered.reverse()
    if spec.data_type == "float32":
        raw_float = struct.unpack(">f", b"".join(w.to_bytes(2, "big") for w in ordered))[0]
        return float(raw_float) * spec.scale + spec.offset
    unsigned = 0
    for word in ordered:
        unsigned = (unsigned << 16) | word
    bits = 16 * spec.width
    signed = (
        unsigned - (1 << bits)
        if spec.data_type.startswith("int") and unsigned >> (bits - 1)
        else unsigned
    )
    return signed * spec.scale + spec.offset


def _to_raw(spec: RegisterSpec, value: float) -> float:
    return (value - spec.offset) / spec.scale


def block_size(specs: list[RegisterSpec]) -> int:
    """Number of registers needed to hold every spec."""
    return max(spec.address + spec.width for spec in specs)


def check_layout(specs: list[RegisterSpec]) -> None:
    """Reject overlapping registers and duplicate metrics."""
    occupied: dict[int, str] = {}
    metrics: set[str] = set()
    for spec in specs:
        if spec.metric in metrics:
            raise ValueError(f"metric {spec.metric} is mapped twice")
        metrics.add(spec.metric)
        for address in range(spec.address, spec.address + spec.width):
            if address in occupied:
                raise ValueError(
                    f"register {address} used by {occupied[address]} and {spec.metric}"
                )
            occupied[address] = spec.metric
