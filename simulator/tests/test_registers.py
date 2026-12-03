import struct

import pytest
from hypothesis import given
from hypothesis import strategies as st

from machinaedge_sim.registers import (
    EncodingError,
    RegisterSpec,
    check_layout,
    decode_value,
    encode_value,
)


def test_known_encoding_of_compressor_temperature() -> None:
    spec = RegisterSpec("temperature", 0, "uint16", scale=0.1)
    assert encode_value(spec, 65.2) == [652]
    assert decode_value(spec, [652]) == pytest.approx(65.2)


def test_float32_big_word_order_is_ieee754_high_word_first() -> None:
    spec = RegisterSpec("pressure", 0, "float32")
    high, low = struct.unpack(">HH", struct.pack(">f", 12.5))
    assert encode_value(spec, 12.5) == [high, low]


def test_float32_little_word_order_swaps_the_words() -> None:
    big = RegisterSpec("pressure", 0, "float32")
    little = RegisterSpec("pressure", 0, "float32", word_order="little")
    assert encode_value(little, 12.5) == list(reversed(encode_value(big, 12.5)))


def test_byte_order_little_swaps_bytes_in_every_register() -> None:
    big = RegisterSpec("x", 0, "uint16")
    little = RegisterSpec("x", 0, "uint16", byte_order="little")
    assert encode_value(big, 0x1234) == [0x1234]
    assert encode_value(little, 0x1234) == [0x3412]


def test_negative_int16_uses_twos_complement() -> None:
    spec = RegisterSpec("x", 0, "int16")
    assert encode_value(spec, -2) == [0xFFFE]
    assert decode_value(spec, [0xFFFE]) == -2


def test_integers_saturate_instead_of_wrapping() -> None:
    spec = RegisterSpec("x", 0, "uint16")
    assert encode_value(spec, 1e9) == [0xFFFF]
    assert encode_value(spec, -5) == [0]


@pytest.mark.parametrize("bad", [float("nan"), float("inf"), float("-inf")])
def test_non_finite_values_are_rejected(bad: float) -> None:
    with pytest.raises(EncodingError):
        encode_value(RegisterSpec("x", 0, "uint16"), bad)


def test_decode_rejects_wrong_register_count_and_out_of_range_words() -> None:
    spec = RegisterSpec("x", 0, "uint32")
    with pytest.raises(EncodingError):
        decode_value(spec, [1])
    with pytest.raises(EncodingError):
        decode_value(RegisterSpec("x", 0, "uint16"), [0x10000])


def test_layout_rejects_overlap_and_duplicates() -> None:
    with pytest.raises(ValueError, match="used by"):
        check_layout([RegisterSpec("a", 0, "float32"), RegisterSpec("b", 1, "uint16")])
    with pytest.raises(ValueError, match="twice"):
        check_layout([RegisterSpec("a", 0, "uint16"), RegisterSpec("a", 1, "uint16")])


def test_zero_scale_is_rejected() -> None:
    with pytest.raises(ValueError, match="scale"):
        RegisterSpec("x", 0, "uint16", scale=0.0)


_ORDERS = st.sampled_from(["big", "little"])


# Property P1 (simulator side): decode(encode(x)) == x, exactly for integer types.
@given(
    data_type=st.sampled_from(["uint16", "int16", "uint32", "int32"]),
    word_order=_ORDERS,
    byte_order=_ORDERS,
    raw=st.integers(min_value=-(2**31), max_value=2**32 - 1),
    scale=st.sampled_from([1.0, 0.1, 0.01, 2.0, 10.0]),
    offset=st.sampled_from([0.0, -40.0, 100.0]),
)
def test_integer_round_trip_is_exact_within_representable_range(
    data_type: str, word_order: str, byte_order: str, raw: int, scale: float, offset: float
) -> None:
    low, high = {
        "uint16": (0, 0xFFFF),
        "int16": (-0x8000, 0x7FFF),
        "uint32": (0, 0xFFFFFFFF),
        "int32": (-0x80000000, 0x7FFFFFFF),
    }[data_type]
    raw = max(low, min(high, raw))
    spec = RegisterSpec("x", 0, data_type, scale, offset, word_order, byte_order)  # type: ignore[arg-type]
    value = raw * scale + offset
    assert decode_value(spec, encode_value(spec, value)) == pytest.approx(
        value, rel=1e-12, abs=1e-9
    )


@given(
    value=st.floats(min_value=-1e6, max_value=1e6, allow_nan=False, allow_infinity=False, width=32),
    word_order=_ORDERS,
    byte_order=_ORDERS,
)
def test_float32_round_trip_is_bit_exact_for_float32_values(
    value: float, word_order: str, byte_order: str
) -> None:
    spec = RegisterSpec("x", 0, "float32", 1.0, 0.0, word_order, byte_order)  # type: ignore[arg-type]
    assert decode_value(spec, encode_value(spec, value)) == value
