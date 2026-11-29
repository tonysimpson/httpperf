FROM docker.io/library/debian:trixie-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates git cmake make gcc g++ pkg-config libssl-dev zlib1g-dev ruby bison
ARG H2O_COMMIT=d3e43fcf00c3e6b17826b95d2d362d646185918a
RUN git clone https://github.com/h2o/h2o /h2o && cd /h2o && git checkout $H2O_COMMIT && git submodule update --init --depth 1
RUN cmake -S /h2o -B /build -DCMAKE_INSTALL_PREFIX=/opt/h2o && make -C /build -j"$(nproc)" h2o && make -C /build install

FROM docker.io/library/debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends libssl3t64 zlib1g && rm -rf /var/lib/apt/lists/*
COPY --from=build /opt/h2o /opt/h2o
ENTRYPOINT ["/opt/h2o/bin/h2o"]
