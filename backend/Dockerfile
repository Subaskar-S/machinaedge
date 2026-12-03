# REST + WebSocket API. Build from the repository root:
#   docker build -f backend/Dockerfile -t machinaedge-backend .
FROM python:3.12-slim AS build
COPY --from=ghcr.io/astral-sh/uv:0.12.18 /uv /usr/local/bin/uv
ENV UV_PROJECT_ENVIRONMENT=/opt/venv UV_COMPILE_BYTECODE=1 UV_LINK_MODE=copy
WORKDIR /src
COPY pyproject.toml uv.lock ./
RUN uv sync --frozen --no-install-project --no-dev --only-group backend

FROM python:3.12-slim AS runtime
# Same uid as the gateway: a WAL reader must be able to open the -shm file next to the database.
RUN useradd --system --uid 10001 --no-create-home --shell /usr/sbin/nologin machinaedge
COPY --from=build /opt/venv /opt/venv
COPY backend/machinaedge_backend /app/machinaedge_backend
ENV PATH=/opt/venv/bin:$PATH PYTHONPATH=/app PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1 \
    MACHINAEDGE_BACKEND_HOST=0.0.0.0 MACHINAEDGE_DB_PATH=/data/gateway.db
USER machinaedge
EXPOSE 8000
HEALTHCHECK --interval=5s --timeout=3s --start-period=5s --retries=5 \
  CMD ["python", "-c", "import urllib.request as u; u.urlopen('http://127.0.0.1:8000/api/health', timeout=2)"]
CMD ["python", "-m", "machinaedge_backend"]
