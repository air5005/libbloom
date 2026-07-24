# syntax=docker/dockerfile:1

FROM ubuntu:24.04 AS toolchain

ARG DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        gcovr \
        meson \
        ninja-build \
        pkg-config \
    && rm -rf /var/lib/apt/lists/*

ENV LC_ALL=C.UTF-8
WORKDIR /workspace/cbloom
COPY . .

# Optional verification image. Building this target fails unless source line,
# function, and branch coverage all remain at 100%.
FROM toolchain AS coverage

RUN meson setup build-coverage \
        -Dbuildtype=debug \
        -Db_coverage=true \
        -Dbenchmarks=false \
        -Dexamples=false \
    && meson compile -C build-coverage \
    && meson test -C build-coverage --print-errorlogs \
    && meson compile -C build-coverage coverage-strict

CMD ["/bin/bash"]

# Default image: release toolchain, source, build tree, tests, examples,
# benchmark, and a staged installation under /opt/cbloom.
FROM toolchain AS build

ARG BUILD_TYPE=release

RUN meson setup build \
        -Dbuildtype="${BUILD_TYPE}" \
        -Dtests=true \
        -Dexamples=true \
        -Dbenchmarks=true \
    && meson compile -C build \
    && meson test -C build --print-errorlogs \
    && DESTDIR=/opt/cbloom meson install -C build

CMD ["/bin/bash"]
