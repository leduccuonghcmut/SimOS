# SimpleOS — Multi-Core Operating System Simulator

[![Build & Sanitizer CI](https://github.com/leduccuonghcmut/OS_assigment/actions/workflows/ci.yml/badge.svg)](https://github.com/leduccuonghcmut/OS_assigment/actions/workflows/ci.yml)

A multi-core operating system simulator implemented in **C** with **POSIX Threads (`pthreads`)**, modeling concurrent CPU scheduling, tick-synchronized virtual hardware, paging-based virtual memory translation, dual-segment (`Data ↑` / `Heap ↓`) address spaces, free-list coalescing, and RAM/SWAP page replacement.

---

## Architecture Overview

```mermaid
flowchart LR
    Config["Config & Proc Files"] --> Loader["Loader Thread"]
    Timer["Virtual Timer (Tick Barrier)"] <--> Loader
    Timer <--> CPUs["N Virtual CPU Threads"]

    Loader --> Sched["MLQ Scheduler (140 Priority Queues)"]
    Sched <--> CPUs

    CPUs --> VM["Virtual Memory Engine (Data ↑ / Heap ↓ + Coalescing)"]
    VM --> PT["Per-Process Page Table (22-bit VA, 256B Pages)"]
    PT --> RAM["Physical RAM (MEMPHY)"]
    PT <-->|"FIFO Swap-Out / Swap-In"| SWAP["SWAP Devices (up to 4x MEMPHY)"]
```

### Key Features

- **Multi-Core Execution & Synchronized Virtual Clock** ([src/os.c](src/os.c), [src/cpu.c](src/cpu.c), [src/timer.c](src/timer.c))
  - Spawns $N$ concurrent CPU worker threads and a process loader thread synchronized tick-by-tick via a single-mutex condition-variable barrier (race-free under ThreadSanitizer).
  - Supports virtual process instructions: `calc`, `alloc` (Data segment), `malloc` (Heap segment), `free`, `read`, `write`.
  - Auto-detects both paging memory configs and legacy scheduler-only configs without recompilation.

- **Multi-Level Queue (MLQ) CPU Scheduler** ([src/sched.c](src/sched.c), [src/queue.c](src/queue.c))
  - `140` fixed priority levels (`0..139`, lower value = higher priority) modeled after Linux priority queues.
  - Each priority queue receives `slot = MAX_PRIO - prio` dispatches per round, combined with Round-Robin preemption (`time_slot`) and automatic slot replenishment when active queues exhaust their quota.
  - Lock-protected scheduling decisions preventing TOCTOU races across concurrent CPUs.

- **Paging Virtual Memory & Heap Go-Down Strategy** ([src/mm.c](src/mm.c), [src/mm-vm.c](src/mm-vm.c), [src/mm-memphy.c](src/mm-memphy.c))
  - **Address Space**: 22-bit virtual address bus (4 MB max), `256 B` pages (14-bit page number, 8-bit offset), per-process 32-bit Page Table Entries (`16,384` entries).
  - **Dual-Segment Layout**:
    - **Data segment (`vmaid = 0`)**: expands upward from `0`.
    - **Heap segment (`vmaid = 1`)**: expands downward from `vmemsz` (**Go-Down strategy**), maximizing usable space with overflow-safe collision detection against the Data segment.
  - **Free-Region Management**: per-VMA address-sorted free list with First-Fit allocation and immediate neighbor **coalescing** on `free()` to prevent external fragmentation.
  - **Swapping & Lifecycle Safety**: 1 RAM + up to 4 SWAP physical devices (supporting random and sequential access modes), FIFO local page eviction, dirty-bit tracking on writes, OOM allocation rollback, strict bounds checking, and complete RAM/SWAP frame reclamation upon process termination.

---

## Page Table Entry (32-bit PTE) Layout

| Bits | Online Page (`Swapped = 0`) | Swapped Page (`Swapped = 1`) |
| :--- | :--- | :--- |
| `31` | `Present` (`1`) | `Present` (`1`) |
| `30` | `Swapped` (`0`) | `Swapped` (`1`) |
| `29` | `Reserved` | `Reserved` |
| `28` | `Dirty` (set on write) | `Dirty` (`0`) |
| `15..27` | `User-defined` | `Swap Offset` (bits `5..25`) |
| `13..14` | `Zero` | `Swap Offset` (bits `5..25`) |
| `5..12` | `FPN` (bits `0..12`, 13-bit Frame Number) | `Swap Offset` (bits `5..25`, 21-bit offset) |
| `0..4` | `FPN` (bits `0..12`) | `Swap Type` (bits `0..4`, SWAP device index) |

---

## Project Structure

```text
.
├── include/               # Public headers (config, PCB, scheduler, paging, MEMPHY, timer)
├── src/
│   ├── os.c               # Simulation entry point, config parser, CPU & loader threads
│   ├── cpu.c              # Virtual CPU instruction dispatcher
│   ├── timer.c            # Synchronized virtual clock barrier
│   ├── loader.c           # Process program parser & PCB initializer
│   ├── sched.c            # Thread-safe MLQ scheduler
│   ├── queue.c            # Priority / FIFO PCB queues
│   ├── mm.c               # Page table operations, frame allocation, VMA initialization
│   ├── mm-vm.c            # Virtual memory engine (Data/Heap Go-Down, coalescing, swap)
│   └── mm-memphy.c        # Physical memory device abstraction (RAM & SWAP)
├── tests/
│   └── test_phase1.c      # Unit, integration, and multi-threaded stress test suite
├── input/                 # Simulation configs and sample virtual programs (input/proc/)
├── output/                # Reference simulation logs
├── .github/workflows/     # GitHub Actions CI (Werror, unit tests, ASan/UBSan, TSan)
└── Makefile               # Build, test, and sanitizer targets
```

---

## Quick Start

### Prerequisites
- Linux / WSL2 with `gcc` (or `clang`), `make`, and POSIX Threads (`-lpthread`).

### Build & Run
```bash
# Compile with strict warnings (-Wall -Wextra -Werror)
make all

# Run the Data + Heap Go-Down simulation
./os os_heap_godown

# Run other included scenarios
./os os_0_mlq_paging
./os os_1_mlq_paging_small_1K   # Small RAM (2 KB = 8 frames) triggering page swapping
./os os_1_singleCPU_mlq         # Single-CPU MLQ scheduling
./os sched_1                    # Legacy scheduler test
```

### Run Tests & Sanitizers
```bash
# Run the 9-test unit & multi-threaded stress suite
make test

# Build and verify under AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer
make asan
./os_asan os_heap_godown

# Build and verify under ThreadSanitizer (race detection)
make tsan
./os_tsan os_1_mlq_paging

# Clean build artifacts
make clean
```

---

## Verification & Quality Assurance

Every push and pull request is automatically verified via **GitHub Actions** ([.github/workflows/ci.yml](.github/workflows/ci.yml)):

- **Zero compiler warnings**: compiled with `-Wall -Wextra -Werror`.
- **9/9 automated tests passing** ([tests/test_phase1.c](tests/test_phase1.c)):
  1. `test_pte_bitmasks` — PTE FPN/Swap bitfield encoding & decoding (including `FPN = 0`).
  2. `test_memphy_modes` — Random & sequential physical device I/O and bounds checking.
  3. `test_process_isolation_and_read_write` — Cross-process physical frame isolation & register writeback.
  4. `test_heap_godown_and_collision` — Downward Heap expansion, Data/Heap collision rejection, and region reuse.
  5. `test_freelist_coalescing` — Out-of-order `free()` coalescing into contiguous regions without `sbrk` growth.
  6. `test_swapping_data_integrity` — Byte-exact data preservation across FIFO swap-out/swap-in + full frame reclamation.
  7. `test_mlq_scheduler` — Priority ordering, slot consumption, and quota replenishment.
  8. `test_loader_malloc_parsing` — Regression test for `calc`/`alloc`/`malloc`/`write`/`read`/`free` parsing.
  9. `test_multithreaded_stress` — Concurrent VM, timer barrier, and scheduler stress under TSan.
- **Memory & Concurrency Safety**: verified with **ASan + LSan + UBSan** (0 memory leaks, 0 UB) and **ThreadSanitizer** (0 data races).

---

## Configuration Format

A simulation config file in `input/` uses the following layout:

```text
[time_slice] [num_cpus] [num_processes]
[ram_sz] [swp0_sz] [swp1_sz] [swp2_sz] [swp3_sz] [vmem_sz]   # Optional (auto-detected)
[arrival_time_0] [proc_file_0] [priority_0]                  # Priority optional
...
```

Example ([input/os_heap_godown](input/os_heap_godown)):
```text
4 2 2
4096 16777216 0 0 0 3145728
0 h0s 0
1 p0s 5
```

---

## Roadmap

- [x] **Phase 1 — Foundation & Correctness**: Fix paging/concurrency/memory bugs, implement Heap Go-Down & free-list coalescing, add unit/stress tests and ASan/UBSan/TSan CI.
- [ ] **Phase 2 — Advanced OS Algorithms**: Configurable allocation policies (Best-Fit / Worst-Fit), ASID-tagged TLB, 2-level page table, pluggable page replacement (FIFO / LRU / Clock), MLFQ & Linux-style CFS (Red-Black Tree), and per-CPU work-stealing runqueues.
- [ ] **Phase 3 — Observability & Visualization**: Perfetto-compatible `trace.json` exporter, automated benchmark runner (waiting/turnaround/response time, TLB hit rate, page-fault rate), and interactive WebAssembly visualizer.
