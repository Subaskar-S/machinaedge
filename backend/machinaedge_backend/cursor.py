"""Opaque paging cursors for the history API: base64url of ``[ts_utc, id]``.

Rows are ordered by ``(ts_utc, id)``, which is unique, so paging with ``(ts_utc, id) > cursor``
returns every row exactly once even when many rows share a timestamp.
"""

import base64
import binascii
import json
from dataclasses import dataclass


class InvalidCursorError(ValueError):
    """The cursor was not produced by this API."""


@dataclass(frozen=True)
class Cursor:
    timestamp: str
    row_id: int

    def encode(self) -> str:
        raw = json.dumps([self.timestamp, self.row_id], separators=(",", ":")).encode()
        return base64.urlsafe_b64encode(raw).decode().rstrip("=")

    @classmethod
    def decode(cls, text: str) -> "Cursor":
        try:
            padded = text + "=" * (-len(text) % 4)
            decoded = json.loads(base64.urlsafe_b64decode(padded.encode()))
        except (binascii.Error, ValueError, UnicodeError) as error:
            raise InvalidCursorError("cursor is not valid") from error
        if (
            not isinstance(decoded, list)
            or len(decoded) != 2
            or not isinstance(decoded[0], str)
            or not isinstance(decoded[1], int)
            or isinstance(decoded[1], bool)
            or decoded[1] < 0
        ):
            raise InvalidCursorError("cursor is not valid")
        return cls(decoded[0], decoded[1])
