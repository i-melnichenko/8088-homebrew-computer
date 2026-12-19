FROM python:3.12-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends make nasm \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work/firmware/8088-mainboard
COPY tests/requirements.txt tests/requirements.txt
RUN pip install --no-cache-dir -r tests/requirements.txt
COPY . .
COPY --from=software . /work/software/

# Rebuild inside Linux rather than trusting a host-generated ROM image.
ARG BIOS_VERSION=dev
ENV BIOS_VERSION=${BIOS_VERSION}
RUN make -B test-images BIOS_VERSION="${BIOS_VERSION}"
CMD ["python", "-m", "unittest", "discover", "-s", "tests", "-v"]
