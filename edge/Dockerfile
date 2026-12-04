# MachinaEdge gateway image. Build from the repository root:
#   docker build -f edge/Dockerfile -t machinaedge-gateway .
# Works for linux/amd64 and linux/arm64 (the build runs natively on the target architecture).

FROM ubuntu:25.10 AS build
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends ninja-build cmake pkg-config g++ \
      nlohmann-json3-dev libmodbus-dev libsqlite3-dev libmosquitto-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt CMakePresets.json ./
COPY cmake ./cmake
COPY edge ./edge
# The gateway only; tests are built by CI. Warnings are errors, like in CI.
RUN cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMACHINAEDGE_BUILD_TESTS=OFF \
      -DMACHINAEDGE_WARNINGS_AS_ERRORS=ON \
 && cmake --build /build --target machinaedge_gateway

FROM ubuntu:25.10 AS runtime
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends libmodbus5 libsqlite3-0 libmosquitto1 \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --uid 10001 --home-dir /data --shell /usr/sbin/nologin machinaedge \
 && mkdir -p /data /etc/machinaedge/machines \
 && chown machinaedge /data
COPY --from=build /build/edge/machinaedge_gateway /usr/local/bin/machinaedge_gateway
COPY config/machines /etc/machinaedge/machines
USER machinaedge
# The database must live on a named Docker volume, never a macOS bind mount (WAL needs shared memory).
VOLUME ["/data"]
ENV MACHINAEDGE_MACHINE_CONFIG_DIR=/etc/machinaedge/machines \
    MACHINAEDGE_DB_PATH=/data/gateway.db
# Docker sends SIGTERM; the gateway stops its threads and exits 0.
STOPSIGNAL SIGTERM
ENTRYPOINT ["/usr/local/bin/machinaedge_gateway"]
