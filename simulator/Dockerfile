# Virtual Modbus machines. Build from the repository root:
#   docker build -f simulator/Dockerfile -t machinaedge-simulator .
FROM python:3.15-slim AS build
COPY --from=ghcr.io/astral-sh/uv:0.12.18 /uv /usr/local/bin/uv
ENV UV_PROJECT_ENVIRONMENT=/opt/venv UV_COMPILE_BYTECODE=1 UV_LINK_MODE=copy
WORKDIR /src
COPY pyproject.toml uv.lock ./
RUN uv sync --frozen --no-install-project --no-dev --only-group simulator

FROM python:3.15-slim AS runtime
RUN useradd --system --uid 10001 --no-create-home --shell /usr/sbin/nologin machinaedge
COPY --from=build /opt/venv /opt/venv
COPY simulator/machinaedge_sim /app/machinaedge_sim
ENV PATH=/opt/venv/bin:$PATH PYTHONPATH=/app PYTHONUNBUFFERED=1 PYTHONDONTWRITEBYTECODE=1 \
    MACHINAEDGE_SIM_BIND_HOST=0.0.0.0
USER machinaedge
# Modbus 5020 and control 5021 are reachable on the Compose network only.
EXPOSE 5020 5021
HEALTHCHECK --interval=5s --timeout=3s --start-period=5s --retries=5 \
  CMD ["python", "-c", "import urllib.request as u; u.urlopen('http://127.0.0.1:5021/health', timeout=2)"]
CMD ["python", "-m", "machinaedge_sim"]
