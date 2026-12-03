# Build environment that mirrors the GitHub Actions C++ job (Ubuntu 24.04, GCC 13).
# Built once by `make linux-check` and reused, so packages are not downloaded again on every run.
# Bump the image tag in the Makefile when this list changes.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends ninja-build cmake pkg-config g++ rsync \
      libgtest-dev nlohmann-json3-dev libmodbus-dev libsqlite3-dev libmosquitto-dev \
 && rm -rf /var/lib/apt/lists/*
