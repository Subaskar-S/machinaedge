"""Property P8: paging returns every sample exactly once, ordered; and the cursor/time helpers."""

import tempfile
from datetime import UTC, datetime
from pathlib import Path

import pytest
from backend_support import GatewayDb, stamp, telemetry_doc
from hypothesis import HealthCheck, given, settings
from hypothesis import strategies as st

from machinaedge_backend.cursor import Cursor, InvalidCursorError
from machinaedge_backend.database import GatewayDatabase
from machinaedge_backend.timeutil import InvalidTimestampError, format_utc, normalise, parse


@given(
    offsets=st.lists(st.integers(min_value=0, max_value=30), min_size=0, max_size=60),
    page_size=st.integers(min_value=1, max_value=12),
    low=st.integers(min_value=0, max_value=30),
    high=st.integers(min_value=0, max_value=30),
)
@settings(max_examples=120, deadline=None, suppress_health_check=[HealthCheck.too_slow])
def test_p8_paging_returns_every_sample_exactly_once_and_in_order(
    offsets: list[int], page_size: int, low: int, high: int
) -> None:
    """Few distinct timestamps (0-30 ms) force many rows to share one, the hard case for paging."""
    start, end = sorted((low, high))
    with tempfile.TemporaryDirectory() as directory:
        gateway = GatewayDb(Path(directory) / "gateway.db")
        stored: list[tuple[str, int, str]] = []  # (timestamp, row id, message id)
        for row_id, offset in enumerate(offsets, start=1):
            document = telemetry_doc(sequence=row_id, offset_ms=offset)
            gateway.add_telemetry(document)
            stored.append((document["timestamp"], row_id, document["message_id"]))
        database = GatewayDatabase(gateway.path)
        if not offsets:
            gateway.close()
            return
        expected = [m for ts, _, m in sorted(stored) if stamp(start) <= ts <= stamp(end)]
        collected: list[str] = []
        cursor: Cursor | None = None
        for _ in range(len(offsets) + 2):  # a page always makes progress, so this bound is safe
            page = database.history("machine-01", stamp(start), stamp(end), page_size, cursor)
            assert len(page.items) <= page_size
            if cursor is not None:
                assert page.items, "a continuation page must never be empty"
            collected += [item.message_id for item in page.items]
            if page.next_cursor is None:
                break
            assert len(page.items) == page_size  # a cursor is only given when more rows exist
            cursor = page.next_cursor
        else:
            pytest.fail("paging did not terminate")
        gateway.close()
    assert collected == expected


@given(timestamp=st.text(max_size=40), row_id=st.integers(min_value=0, max_value=2**40))
def test_a_cursor_survives_a_round_trip_whatever_the_timestamp_text(
    timestamp: str, row_id: int
) -> None:
    cursor = Cursor(timestamp, row_id)
    assert Cursor.decode(cursor.encode()) == cursor


@given(garbage=st.text(max_size=60))
def test_a_cursor_that_this_api_did_not_make_is_rejected_or_harmless(garbage: str) -> None:
    try:
        Cursor.decode(garbage)
    except InvalidCursorError:
        return  # rejected cleanly: never any other exception type


@pytest.mark.parametrize("text", ["", "e30", "WyJ4Il0", "WyJ4IiwgLTFd", "WyJ4IiwgdHJ1ZV0"])
def test_malformed_cursors_are_rejected(text: str) -> None:
    with pytest.raises(InvalidCursorError):
        Cursor.decode(text)


@pytest.mark.parametrize(
    ("text", "expected"),
    [
        ("2026-12-04T10:30:00Z", "2026-12-04T10:30:00.000Z"),
        ("2026-12-04T10:30:00.25Z", "2026-12-04T10:30:00.250Z"),
        ("2026-12-04T10:30:00.123987Z", "2026-12-04T10:30:00.123Z"),  # truncated, not rounded
    ],
)
def test_client_timestamps_are_normalised_to_the_stored_millisecond_format(
    text: str, expected: str
) -> None:
    assert normalise(text) == expected


@pytest.mark.parametrize(
    "text",
    [
        "",
        "yesterday",
        "2026-12-04T10:30:00",
        "2026-12-04T10:30:00+00:00",
        "2026-12-04T10:30:00-05:00",
        "2026-12-04t10:30:00z",
        "2026-13-01T00:00:00Z",
        "2026-12-04T25:00:00Z",
        "2026-12-04T10:30:00.1234567Z",
    ],
)
def test_offsets_local_times_and_impossible_dates_are_rejected(text: str) -> None:
    with pytest.raises(InvalidTimestampError):
        normalise(text)


@given(
    st.datetimes(
        min_value=datetime(2000, 1, 1), max_value=datetime(2100, 1, 1), timezones=st.just(UTC)
    )
)
def test_format_and_parse_agree_to_the_millisecond(moment: datetime) -> None:
    text = format_utc(moment)
    assert text.endswith("Z")
    assert normalise(text) == text
    assert abs((parse(text) - moment).total_seconds()) < 0.001
