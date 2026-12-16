FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    g++ \
    clang \
    libclang-rt-dev \
    make \
    valgrind \
    gdb \
    procps \
    time \
    python3 \
    nodejs \
    golang-go \
    rustc \
    default-jdk-headless \
    php-cli \
    lua5.4 \
    luajit \
    zig \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace

CMD ["bash"]
