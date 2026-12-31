# ARM / Raspberry Pi Co-Residency Detection

The x86 tools in the parent folder lock the **memory bus** with a split-lock
atomic (`lock xaddq` across a cache line). ARM forbids unaligned atomics, so
that technique cannot be ported. These tools detect co-residency a different,
ARM-valid way: **memory-bandwidth contention**.

## Mechanism

| Tool | Role |
|---|---|
| `mem_bw_sender.c` | Runs one streaming thread per core (minus one, left for the receiver), each over a buffer larger than the cache — together they saturate the one shared memory controller. A single thread usually can't, which is why it must be multi-threaded. |
| `mem_lat_receiver.c` | Chases a random pointer cycle through a buffer larger than the cache; every access misses to DRAM. Times accesses with `CLOCK_MONOTONIC` (the ARM architected counter — high resolution on the Pi) and reports the **minimum** of many samples per round, which filters out scheduler preemption so a cache-resident busy neighbour doesn't register. Latency rises when the sender hogs bandwidth. |

Both are portable C — timing uses `clock_gettime`, not `rdtsc` — so they build
on 32-bit Raspbian (armhf), 64-bit Pi OS (aarch64), and x86.

## Negative control

The control is the sender's **buffer size**:

- `./mem_bw_sender` (default 128 MiB) exceeds the cache → real DRAM traffic → **signal expected**.
- `./mem_bw_sender 16` (16 KiB) fits in L1/L2 → just as CPU-busy but **no** DRAM traffic → **no signal expected**.

If the receiver crosses the threshold for the hog but not the 16 KiB control,
the cause is memory-bandwidth contention, not merely a busy CPU neighbour.

## Run (Docker / Podman on the Pi)

```sh
docker build -t covert-pi .

# Terminal 1 — receiver first (establishes baseline)
docker run --rm -it covert-pi ./mem_lat_receiver

# Terminal 2 — bandwidth hog (expect CO-RESIDENT)
docker run --rm -it covert-pi ./mem_bw_sender

# Terminal 2 — negative control instead (expect not co-resident)
docker run --rm -it covert-pi ./mem_bw_sender 16
```

## Run without Docker (native)

```sh
make
./mem_lat_receiver        # terminal 1
./mem_bw_sender           # terminal 2
```

## Tuning

- `./mem_lat_receiver <MiB> <threshold>` — grow the buffer past your Pi's cache
  (Pi 4: 1 MiB L2; Pi 5: 2 MiB L2 + SLC) and tune the ratio, e.g.
  `./mem_lat_receiver 128 1.3`.
- A single Pi is always "co-resident" with itself — this measures whether a
  bandwidth-hungry neighbour is detectable, which is the co-residency signal.
