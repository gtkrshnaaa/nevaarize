FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    g++ \
    clang \
    libclang-rt-18-dev \
    make \
    valgrind \
    gdb \
    procps \
    time \
    python3 \
    nodejs \
    golang-go \
    rustc \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace

CMD ["bash"]
