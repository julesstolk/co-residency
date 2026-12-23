# Memory Bus Covert-Channel Tools

Implements the **memory locking** and **memory probing** co-residency
detection techniques from:

> Varadarajan et al., "A Placement Vulnerability Study in Multi-Tenant
> Public Clouds", USENIX Security 2015, §4.1.

---

## Files

| File | Role |
|---|---|
| `mem_lock_sender.c` | Sender — locks memory bus via split-lock atomic ops |
| `mem_probe_receiver.c` | Receiver — pointer-chase buffer; measures DRAM latency |
| `mem_lock_receiver.c` | Receiver — measures atomic-op throughput drop |
| `Dockerfile` | Multi-stage build; Alpine base; ~6 MB image |
| `compose.yaml` | Runs sender + receiver as a matched pair |

---

## Build & Run (Docker / Podman)

```sh
# Build the image
docker build -t covert-channel .
# or: podman build -t covert-channel .

# Terminal 1 — start the receiver first (establishes baseline)
docker run --rm -it covert-channel ./mem_probe_receiver
# or the lock receiver:
docker run --rm -it covert-channel ./mem_lock_receiver

# Terminal 2 — start the sender after the baseline is printed
docker run --rm -it covert-channel ./mem_lock_sender
```

Or with Compose (sender starts first, receiver follows):

```sh
docker compose up
# or: podman compose up
```

---

## Why no special flags are needed

The memory bus is a **physical hardware resource** shared by everything
running on the same machine — processes, containers, VMs.  No network
configuration is needed; the covert channel crosses container boundaries
automatically as long as both containers run on the same host.

---

## Split-lock on Linux (kernel ≥ 5.8)

The sender uses `lock xaddq` on cache-line-crossing addresses (a
"split-lock").  Modern Linux kernels serialise these by default.

Check the host setting (run on the host, not inside the container):

```sh
cat /proc/sys/kernel/split_lock_mitigate
# 0 = off (fastest, most noise), 1 = serialise (default), 2 = SIGBUS
```

If your kernel returns `2` the sender will crash with SIGBUS.  Lower it:

```sh
echo 1 | sudo tee /proc/sys/kernel/split_lock_mitigate
```

**Windows (Docker Desktop / Podman Desktop):** split locks are
serialised silently by the Windows kernel — no action needed.

---

## Interpreting results

The receiver prints a slowdown ratio and status every ~100 ms:

```
Measurement  Median (cycles)    Ratio      Status
-----------  ---------------    -----      ------
1            142300             1.012      not co-resident
2            143100             1.018      not co-resident
3            487200             3.421      *** CO-RESIDENT ***
```

A ratio above the threshold (default **1.5×**) means the sender's
bus contention is visible to the receiver — both are on the same
physical memory bus.

Override the threshold:

```sh
docker run --rm -it covert-channel ./mem_probe_receiver 16 20 16384
#                                                        ^LLC MB ^ways ^sets
docker run --rm -it covert-channel ./mem_lock_receiver 2.0
#                                                       ^threshold
```

---

## Build without Docker (GCC / MinGW)

```sh
make           # Linux or MinGW-w64
mingw32-make   # Windows CMD / PowerShell with MinGW
```
