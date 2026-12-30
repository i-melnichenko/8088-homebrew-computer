FROM python:3.12-slim
# The tests assemble small programs and compile the Smart I/O host tests.
RUN apt-get update \
    && apt-get install -y --no-install-recommends cmake g++ nasm ninja-build \
    && rm -rf /var/lib/apt/lists/*
COPY requirements.txt /
RUN pip install --no-cache-dir -r /requirements.txt
COPY scripts/*.py /scripts/
WORKDIR /work
CMD ["python", "-m", "unittest", "discover", "-s", "test", "-v"]
