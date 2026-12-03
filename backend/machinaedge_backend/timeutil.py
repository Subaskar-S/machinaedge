"""UTC timestamps on the wire: ISO 8601 with a mandatory ``Z`` suffix, millisecond resolution."""

import re
from datetime import UTC, datetime

_WIRE = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(\.\d{1,6})?Z$")


class InvalidTimestampError(ValueError):
    """The text is not a UTC timestamp in the contract format."""


def format_utc(moment: datetime) -> str:
    """``2026-12-04T10:30:00.250Z``, truncated (never rounded) to milliseconds, like the gateway."""
    utc = moment.astimezone(UTC)
    return utc.isoformat(timespec="milliseconds").removesuffix("+00:00") + "Z"


def now_utc() -> str:
    return format_utc(datetime.now(UTC))


def normalise(text: str) -> str:
    """Validate a client supplied timestamp and return it in the stored format.

    Offsets and local times are rejected on purpose (see docs/data-contracts.md): comparing the
    stored text lexicographically is only correct when every timestamp has the same shape.
    """
    if not _WIRE.fullmatch(text):
        raise InvalidTimestampError("expected UTC ISO 8601 ending in Z, e.g. 2026-12-04T10:30:00Z")
    try:
        parsed = datetime.fromisoformat(text)
    except ValueError as error:
        raise InvalidTimestampError("not a real date and time") from error
    return format_utc(parsed)


def parse(text: str) -> datetime:
    """Parse a timestamp known to be valid (from the database or the gateway)."""
    return datetime.fromisoformat(text).astimezone(UTC)
