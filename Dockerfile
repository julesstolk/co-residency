# ── Stage 1: build ────────────────────────────────────────────────────────────
FROM alpine:3.20 AS builder

RUN apk add --no-cache gcc musl-dev make

WORKDIR /src
COPY mem_lock_sender.c mem_aligned_sender.c mem_probe_receiver.c mem_lock_receiver.c Makefile ./

RUN make

# ── Stage 2: minimal runtime image ────────────────────────────────────────────
FROM alpine:3.20

WORKDIR /app
COPY --from=builder \
        /src/mem_lock_sender \
        /src/mem_aligned_sender \
        /src/mem_probe_receiver \
        /src/mem_lock_receiver \
        ./

# No default ENTRYPOINT — caller names the binary:
#   docker run --rm covert-channel ./mem_lock_sender      (split-lock sender)
#   docker run --rm covert-channel ./mem_aligned_sender   (negative control)
#   docker run --rm covert-channel ./mem_probe_receiver
#   docker run --rm covert-channel ./mem_lock_receiver
