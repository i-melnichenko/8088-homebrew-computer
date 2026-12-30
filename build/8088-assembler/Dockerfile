FROM python:3.12-slim AS jwasm
RUN apt-get update \
    && apt-get install -y --no-install-recommends gcc libc6-dev make \
    && rm -rf /var/lib/apt/lists/*
ADD --checksum=sha256:1f87df98a18a556f8c54e79199e7f9048a400363a7a6cdbfea1e57c7e1506c62 \
    https://codeload.github.com/JWasm/JWasm/zip/a5c4ea03cc0545a15d81a354251b5f534bef7a1b /src/jwasm.zip
RUN python -m zipfile -e /src/jwasm.zip /src \
    && make -C /src/JWasm-* -f GccUnix.mak CC=gcc -j2 \
    && mkdir /jwasm && cp /src/JWasm-*/GccUnixR/jwasm /src/JWasm-*/[Ll]icense* /jwasm/

# NASM for the sources in this repository, JWasm for Zork, Python for its build.py.
FROM python:3.12-slim
RUN apt-get update \
    && apt-get install -y --no-install-recommends nasm \
    && rm -rf /var/lib/apt/lists/*
COPY --from=jwasm /jwasm/ /opt/jwasm/
ENV PATH="/opt/jwasm:${PATH}"
COPY scripts/*.awk /scripts/
WORKDIR /work
