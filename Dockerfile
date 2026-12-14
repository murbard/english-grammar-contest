FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    g++ make libgmp-dev libmpfr-dev python3 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /contest
COPY Makefile ./
COPY src/ ./src/
COPY tools/ ./tools/
COPY tests/ ./tests/

RUN make all

ENTRYPOINT ["/contest/gfc"]
