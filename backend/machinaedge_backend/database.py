"""Read-only access to the gateway's SQLite database.

The gateway is the only writer (docs/architecture.md). This module opens the file with ``mode=ro``
and ``query_only`` and never writes. A WAL reader must be able to create the ``-shm`` file, so the
volume holding the database must not be mounted read-only.

Every query uses bound parameters. Rows whose JSON no longer matches the contract are skipped and
logged rather than served: the backend must not pass invalid data to the dashboard.
"""

import logging
import sqlite3
from collections.abc import Iterator
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Literal

from pydantic import ValidationError

from machinaedge_backend.cursor import Cursor
from machinaedge_backend.models import AnomalyEvent, TelemetryMessage

LOGGER = logging.getLogger(__name__)
BUSY_TIMEOUT_MS = 2000

Order = Literal["asc", "desc"]


class DatabaseUnavailableError(RuntimeError):
    """The database file is missing or cannot be read (gateway not started yet, volume missing)."""


@dataclass(frozen=True)
class MachineRow:
    machine_id: str
    gateway_id: str | None
    last_seen: str | None
    sample_count: int


@dataclass(frozen=True)
class HistoryPage:
    items: list[TelemetryMessage]
    next_cursor: Cursor | None


class GatewayDatabase:
    def __init__(self, path: Path) -> None:
        self._path = path

    @contextmanager
    def _connect(self) -> Iterator[sqlite3.Connection]:
        if not self._path.is_file():
            raise DatabaseUnavailableError(f"database file {self._path} does not exist")
        try:
            connection = sqlite3.connect(
                f"{self._path.resolve().as_uri()}?mode=ro",
                uri=True,
                timeout=BUSY_TIMEOUT_MS / 1000,
            )
        except sqlite3.Error as error:
            raise DatabaseUnavailableError(str(error)) from error
        try:
            connection.execute("PRAGMA query_only = ON")
            yield connection
        except sqlite3.Error as error:
            raise DatabaseUnavailableError(str(error)) from error
        finally:
            connection.close()

    def telemetry_rows(self) -> int:
        with self._connect() as connection:
            row = connection.execute("SELECT COUNT(*) FROM telemetry").fetchone()
            return int(row[0])

    def outbox_pending(self) -> int | None:
        """Rows stored but not yet acknowledged by the broker; None without an outbox table."""
        with self._connect() as connection:
            try:
                row = connection.execute(
                    "SELECT COUNT(*) FROM outbox WHERE sent_utc IS NULL"
                ).fetchone()
            except sqlite3.OperationalError:
                return None
            return int(row[0])

    def last_telemetry_at(self) -> str | None:
        with self._connect() as connection:
            row = connection.execute("SELECT MAX(ts_utc) FROM telemetry").fetchone()
            return None if row[0] is None else str(row[0])

    def machines(self) -> list[MachineRow]:
        with self._connect() as connection:
            rows = connection.execute(
                "SELECT machine_id, MAX(gateway_id), MAX(ts_utc), COUNT(*) "
                "FROM telemetry GROUP BY machine_id ORDER BY machine_id"
            ).fetchall()
        return [MachineRow(str(r[0]), str(r[1]), str(r[2]), int(r[3])) for r in rows]

    def latest(self, machine_id: str) -> TelemetryMessage | None:
        with self._connect() as connection:
            row = connection.execute(
                "SELECT payload_json FROM telemetry WHERE machine_id = ? "
                "ORDER BY ts_utc DESC, id DESC LIMIT 1",
                (machine_id,),
            ).fetchone()
        return _telemetry(str(row[0])) if row else None

    def history(
        self,
        machine_id: str,
        start: str,
        end: str,
        limit: int,
        after: Cursor | None = None,
    ) -> HistoryPage:
        """Samples with ``start <= timestamp <= end``, ascending, at most ``limit``."""
        sql = (
            "SELECT id, ts_utc, payload_json FROM telemetry "
            "WHERE machine_id = ? AND ts_utc >= ? AND ts_utc <= ? "
        )
        params: list[str | int] = [machine_id, start, end]
        if after is not None:
            sql += "AND (ts_utc > ? OR (ts_utc = ? AND id > ?)) "
            params += [after.timestamp, after.timestamp, after.row_id]
        sql += "ORDER BY ts_utc, id LIMIT ?"
        params.append(limit + 1)  # one extra row tells whether another page exists
        with self._connect() as connection:
            rows = connection.execute(sql, params).fetchall()
        more = len(rows) > limit
        page = rows[:limit]
        items = [m for r in page if (m := _telemetry(str(r[2]))) is not None]
        next_cursor = Cursor(str(page[-1][1]), int(page[-1][0])) if more and page else None
        return HistoryPage(items, next_cursor)

    def anomalies(
        self,
        machine_id: str | None,
        severity: str | None,
        start: str | None,
        end: str | None,
        limit: int,
        order: Order,
    ) -> list[AnomalyEvent]:
        clauses: list[str] = []
        params: list[str | int] = []
        if machine_id is not None:
            clauses.append("machine_id = ?")
            params.append(machine_id)
        if severity is not None:
            clauses.append("severity = ?")
            params.append(severity)
        if start is not None:
            clauses.append("ts_utc >= ?")
            params.append(start)
        if end is not None:
            clauses.append("ts_utc <= ?")
            params.append(end)
        where = f"WHERE {' AND '.join(clauses)} " if clauses else ""  # fixed fragments only
        direction = "DESC" if order == "desc" else "ASC"
        sql = (
            f"SELECT payload_json FROM anomalies {where}"  # noqa: S608 - no user text in the SQL
            f"ORDER BY ts_utc {direction}, id {direction} LIMIT ?"
        )
        params.append(limit)
        with self._connect() as connection:
            rows = connection.execute(sql, params).fetchall()
        return [e for r in rows if (e := _anomaly(str(r[0]))) is not None]

    def anomaly_by_id(self, event_id: str) -> AnomalyEvent | None:
        with self._connect() as connection:
            row = connection.execute(
                "SELECT payload_json FROM anomalies WHERE event_id = ?", (event_id,)
            ).fetchone()
        return None if row is None else _anomaly(str(row[0]))


def _telemetry(text: str) -> TelemetryMessage | None:
    try:
        return TelemetryMessage.model_validate_json(text)
    except ValidationError:
        LOGGER.warning("skipping a stored telemetry row that violates telemetry.v1")
        return None


def _anomaly(text: str) -> AnomalyEvent | None:
    try:
        return AnomalyEvent.model_validate_json(text)
    except ValidationError:
        LOGGER.warning("skipping a stored anomaly row that violates anomaly-event.v1")
        return None
