# /// script
# requires-python = ">=3.12"
# dependencies = ["mcp>=1.12,<2"]
# ///
"""Read-only SQLite MCP server for inspecting the MachinaEdge gateway database.

The gateway is the only writer of the database (see .kiro/steering/architecture.md), so this
server opens it with ``mode=ro`` and ``PRAGMA query_only`` and accepts only a single SELECT/WITH
statement. Usage: ``uv run --script tools/mcp/sqlite_readonly.py <path-to-db>``.
"""

import re
import sqlite3
import sys
from pathlib import Path
from typing import Any

from mcp.server.fastmcp import FastMCP

MAX_ROWS = 500
_IDENTIFIER = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
_READ_ONLY_START = re.compile(r"^\s*(select|with|explain)\b", re.IGNORECASE)

mcp = FastMCP("machinaedge-sqlite-readonly")
_db_path: Path | None = None


def _connect() -> sqlite3.Connection:
    if _db_path is None:
        raise RuntimeError("database path not configured")
    if not _db_path.exists():
        raise FileNotFoundError(f"database not found: {_db_path} (start the gateway first)")
    connection = sqlite3.connect(f"{_db_path.resolve().as_uri()}?mode=ro", uri=True, timeout=2.0)
    connection.execute("PRAGMA query_only = ON")
    connection.row_factory = sqlite3.Row
    return connection


def _run(sql: str, params: tuple[Any, ...] = ()) -> list[dict[str, Any]]:
    with _connect() as connection:
        cursor = connection.execute(sql, params)
        return [dict(row) for row in cursor.fetchmany(MAX_ROWS)]


@mcp.tool()
def list_tables() -> list[str]:
    """List user tables in the MachinaEdge database."""
    rows = _run("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'")
    return [row["name"] for row in rows]


@mcp.tool()
def describe_table(table: str) -> list[dict[str, Any]]:
    """Return column definitions of a table."""
    if not _IDENTIFIER.match(table):
        raise ValueError("invalid table name")
    return _run(f"PRAGMA table_info({table})")


@mcp.tool()
def query(sql: str) -> list[dict[str, Any]]:
    """Run ONE read-only SELECT/WITH statement. At most 500 rows are returned."""
    statement = sql.strip().rstrip(";")
    if ";" in statement or not _READ_ONLY_START.match(statement):
        raise ValueError("only a single SELECT/WITH/EXPLAIN statement is allowed")
    return _run(statement)


def main() -> None:
    global _db_path
    if len(sys.argv) != 2:
        raise SystemExit("usage: sqlite_readonly.py <path-to-db>")
    _db_path = Path(sys.argv[1])
    mcp.run()


if __name__ == "__main__":
    main()
