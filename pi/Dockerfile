# ── Stage 1: build ────────────────────────────────────────────────────────────
# alpine is multi-arch: on the Pi, `docker build` automatically pulls the
# arm64 (or armv7) variant, so the binaries are native ARM — no emulation.
FROM alpine:3.20 AS builder

RUN apk add --no-cache gcc musl-dev make

WORKDIR /src
COPY mem_bw_sender.c mem_lat_receiver.c Makefile ./

RUN make

# ── Stage 2: minimal runtime image ────────────────────────────────────────────
FROM alpine:3.20

WORKDIR /app
COPY --from=builder /src/mem_bw_sender /src/mem_lat_receiver ./

# No default ENTRYPOINT — caller names the binary:
#   docker run --rm covert-pi ./mem_lat_receiver      (start first: baseline)
#   docker run --rm covert-pi ./mem_bw_sender         (hog → expect signal)
#   docker run --rm covert-pi ./mem_bw_sender 16      (control → expect none)
