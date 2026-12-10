FROM ubuntu:24.04 AS build

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    ca-certificates \
    cmake \
    git \
    libcares-dev \
    libhiredis-dev \
    libjsoncpp-dev \
    libpq-dev \
    libssl-dev \
    pkg-config \
    uuid-dev \
    zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src/core-cpp
COPY core-cpp/ ./
RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build /build --target sen322_server -j2

FROM ubuntu:24.04 AS runtime

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates \
    libcares2 \
    libhiredis1.1.0 \
    libjsoncpp25 \
    libpq5 \
    libssl3 \
    libuuid1 \
    zlib1g \
    && rm -rf /var/lib/apt/lists/*

COPY --from=build /build/sen322_server /app/sen322_server
COPY --from=build /build/_deps/redis_plus_plus-build/libredis++.so* /usr/local/lib/
COPY core-cpp/config.docker.json /app/config.json
COPY redis/register.lua /app/redis/register.lua
RUN ldconfig

WORKDIR /app
EXPOSE 8081
CMD ["./sen322_server", "/app/config.json"]
