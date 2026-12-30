FROM golang:1.26-alpine
# Any user can run the tool. The binaries need no C library.
ENV GOCACHE=/tmp/go-build GOTOOLCHAIN=local CGO_ENABLED=0
WORKDIR /work
