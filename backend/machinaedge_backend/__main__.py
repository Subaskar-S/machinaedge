"""Run the backend: ``python -m machinaedge_backend`` (settings from MACHINAEDGE_* variables)."""

import logging

import uvicorn

from machinaedge_backend.app import create_app
from machinaedge_backend.config import Settings


def main() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s %(message)s")
    settings = Settings.from_env()
    uvicorn.run(create_app(settings), host=settings.http_host, port=settings.http_port)


if __name__ == "__main__":
    main()
