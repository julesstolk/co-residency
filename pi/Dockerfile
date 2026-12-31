# The official `gcc` image already contains gcc + make, so there is NO
# package download at build time — nothing reaches out to the Alpine/Debian
# package CDNs that the Pi's network keeps timing out on.  It is multi-arch:
# on the Pi, `docker build` pulls the arm64 (or armv7) variant, so the
# binaries are native ARM — no emulation.
FROM gcc:13

WORKDIR /app
COPY mem_bw_sender.c mem_lat_receiver.c Makefile ./

RUN make

# No default ENTRYPOINT — caller names the binary:
#   docker run --rm covert-pi ./mem_lat_receiver      (start first: baseline)
#   docker run --rm covert-pi ./mem_bw_sender         (hog → expect signal)
#   docker run --rm covert-pi ./mem_bw_sender 16      (control → expect none)
