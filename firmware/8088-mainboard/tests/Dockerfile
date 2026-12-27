FROM python:3.12-slim

RUN apt-get update \
    && apt-get install -y --no-install-recommends make nasm \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work/firmware/8088-mainboard
COPY tests/requirements.txt tests/requirements.txt
RUN pip install --no-cache-dir -r tests/requirements.txt
COPY . .
# Only test-images sources. Older checkouts may have originals next to the adapters.
COPY --from=software home8088/ /work/software/home8088/
COPY --from=software msdos3/boot.asm /work/software/msdos3/
COPY --from=software msdos3/programs/smartio/ /work/software/msdos3/programs/smartio/
COPY --from=software qnx/io.asm /work/software/qnx/

# Rebuild inside Linux rather than trusting a host-generated ROM image.
ARG BIOS_VERSION=dev
ENV BIOS_VERSION=${BIOS_VERSION}
RUN make -B test-images BIOS_VERSION="${BIOS_VERSION}"
CMD ["python", "-m", "unittest", "discover", "-s", "tests", "-v"]
