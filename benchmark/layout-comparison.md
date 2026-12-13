# Fixed-capacity pools: split and interleaved layouts

**Result.** With a 64 MiB pool of 64-byte payloads, the split implementation sustained **47.51 million** shuffled release/allocation pairs per second. The previous main branch sustained **10.01 million**. Writing every payload reduced the split result to **39.34 million**. A small shared pool gave a less favorable result. Its four-thread median fell from **4.34 to 4.14 million** pairs per second, with substantial overlap between the two distributions.

[Source](layout-benchmark.c) · [351 raw measurements](layout-samples.csv) · [Layout and migration](../README.md)

## 1. What changed

The reference implementations are the published [v0.1.5](https://github.com/array2d/blockmalloc/tree/v0.1.5) (`release`) and the pre-change [main branch](https://github.com/array2d/blockmalloc/tree/b13c2d2d3608f3d4094bb56cc79628e26e2af406) (`old`). Both interleave headers and payloads. The [candidate](../include/blockmalloc/blockmalloc.h) (`split`) groups headers at the start and places the payload array against the end. It also caches capacity and separates the allocation counter from the header width. These measurements compare complete implementations. They cannot isolate the effect of any one change.

**Table 1. Capacity stays constant while the header footprint shrinks.** These are address calculations for a 4096-byte pool, 64-byte payloads, a 64-byte-aligned base and 64-byte cache lines. The metadata record sits outside the pool. Record sizes are for the tested 64-bit builds.

| Property | Old main | Split |
|---|---:|---:|
| Capacity | 62 | 62 |
| Header bytes | 124 | 124 |
| Unused pool bytes | 4 at end | 4 between arrays |
| First payload offset | 2 | 128 |
| Cache lines containing headers | 62 | 2 |
| Payloads crossing a cache line | 61 | 0 |
| Metadata bytes per pool | 48 | 64 |

A split pool does not guarantee universal alignment. The end address and payload size must both be multiples of the desired alignment. For instance, shifting the aligned base by one byte misaligns all 62 payloads. We did not collect hardware cache misses.

## 2. Measurements

**Table 2. The largest gains occurred on shuffled, header-only operations in large pools.** Each entry shows median throughput in millions of pairs per second followed by the 25th and 75th percentiles (third and seventh sorted values of nine). The change is the ratio of unrounded split and old-main medians minus one. One pair counts one release and one allocation. MiB and KiB denote powers of 1024.

| Pool | Payload bytes | Workload | v0.1.5 | Old main | Split | Change |
|---:|---:|---|---:|---:|---:|---:|
| 256 KiB | 64 | ordered | 67.27 (67.17–67.33) | 66.35 (66.23–66.47) | 67.96 (67.89–68.00) | +2.4% |
| 256 KiB | 64 | shuffled | 64.99 (64.55–65.79) | 65.94 (64.33–66.19) | 68.03 (68.02–68.10) | +3.2% |
| 256 KiB | 64 | shuffled-write | 60.02 (59.84–60.16) | 58.50 (58.32–58.52) | 60.55 (60.43–60.56) | +3.5% |
| 32 MiB | 8 | ordered | 63.08 (63.05–63.11) | 62.22 (62.19–62.23) | 65.83 (65.81–65.93) | +5.8% |
| 32 MiB | 8 | shuffled | 12.36 (12.27–12.41) | 12.16 (12.11–12.22) | 34.63 (33.50–35.50) | +184.8% |
| 32 MiB | 8 | shuffled-write | 13.19 (13.11–13.23) | 13.22 (13.10–13.28) | 20.65 (19.88–21.20) | +56.2% |
| 64 MiB | 64 | ordered | 54.19 (54.14–54.23) | 53.49 (53.45–53.57) | 66.67 (66.63–66.76) | +24.6% |
| 64 MiB | 64 | shuffled | 10.01 (9.97–10.07) | 10.01 (9.91–10.04) | 47.51 (47.48–47.57) | +374.6% |
| 64 MiB | 64 | shuffled-write | 10.70 (10.67–10.73) | 10.61 (10.57–10.64) | 39.34 (39.15–39.48) | +270.9% |
| 64 MiB | 256 | ordered | 21.70 (21.24–21.89) | 21.17 (20.85–21.74) | 66.91 (66.86–66.99) | +216.0% |
| 64 MiB | 256 | shuffled | 9.89 (9.65–10.03) | 9.88 (9.85–9.98) | 50.78 (50.76–50.85) | +414.0% |
| 64 MiB | 256 | shuffled-write | 9.47 (9.38–9.48) | 9.25 (9.12–9.27) | 24.47 (24.30–24.49) | +164.5% |
| 256 KiB | 64 | concurrent-write | 5.88 (4.77–6.48) | 4.34 (4.26–5.10) | 4.14 (3.71–6.39) | -4.6% |

In the 64 MiB / 64-byte case, 986,895 four-byte headers occupy 3,947,580 contiguous bytes. This fits within the processor's 16 MiB last-level cache. The interleaved headers span nearly the entire pool. The difference is consistent with improved locality. Writing payloads touches the larger region again. The two small-pool single-thread results for ordered and shuffled reuse differ by less than 4% between old main and split.

**Four-thread limit.** The split implementation beat old main in four of nine paired rounds. All workers share a single spin lock. The timed region includes thread creation and joining, and the threads start without a barrier. Treat the lower median as a possible regression. This experiment cannot establish a contention improvement or predict scaling with core count.

## 3. Method

- **Host.** Ubuntu 22.04.5, Linux 6.8.0-110-generic, Intel Core i9-9900KF, 8 physical cores, 16 hardware threads. GCC 11.4.0, C11, `-O3 -pthread`. All versions used the same four allowed physical cores (2 through 5). Scheduling within the set, CPU frequency and background activity were uncontrolled.
- **Single thread.** Allocate a 4096-byte-aligned pool, touch its pages and fill to exhaustion. Free every index in ascending or shuffled order, then allocate until full and check every returned index against the reversed release order. The shuffle uses xorshift32 with seed 20261213. The write case fills every byte after each allocation. Each mode gets one untimed pass, then enough full passes to exceed one million pairs. Initial allocation and shuffle time are excluded.
- **Four threads.** Each worker allocates batches of 32 blocks, writes 64 bytes to each and releases the batch. Each worker runs 2048 batches. One warm-up run precedes the timed run. At most 128 live blocks share the pool. This is a small hot working set.
- **Sampling.** Each process executes all 13 cases in the same order. Rotate the three executables across nine rounds. Record elapsed monotonic nanoseconds and completed pairs. Compute millions of pairs per second as `1000 × pairs / nanoseconds`. No samples were discarded.
- **Scope.** The tests exercise reuse. They do not measure initialization, operating-system allocation, recovery after process death or downstream application throughput. No consumer may resize a live pool or reopen an interleaved pool as a split pool.

## 4. Reproduction

Run in Bash from the repository root at the candidate revision on Linux with the two Git references available. Change the processor set if cores 2 through 5 are unavailable. The commands leave the checked-in measurements intact.

```sh
set -eo pipefail
mkdir -p build/compare/{old,release,split}
git archive v0.1.5 include src | tar xf - -C build/compare/release
git archive b13c2d2d3608f3d4094bb56cc79628e26e2af406 include src | tar xf - -C build/compare/old
cp -R include src benchmark build/compare/split/
cd build/compare
for version in release old split; do
  flags=-DINTERLEAVED
  if [ "$version" = split ]; then flags=; fi
  gcc -O3 -std=c11 -pthread $flags -I"$version/include" split/benchmark/layout-benchmark.c "$version/src/blockmalloc.c" -o "$version/measure"
done
echo 'round,version,pool_bytes,payload_bytes,workload,pairs,nanoseconds' > layout-samples.csv
for round in $(seq 1 9); do
  case $((round % 3)) in
    1) order="old split release" ;;
    2) order="split release old" ;;
    0) order="release old split" ;;
  esac
  for version in $order; do
    taskset -c 2,3,4,5 "$version/measure" | sed "s/^/$round,$version,/" >> layout-samples.csv
  done
  echo "round $round"; wc -l layout-samples.csv
done
```

The layout benchmark uses the same workload source for all versions. Only the address calculation differs in the driver. The interleaved calculation is confined to the benchmark.

## 5. Correctness checks

The [layout test](../tutorial/02_alloc_max.c) enumerates each byte boundary for 16,705 small pool configurations, tests both width transitions and checks that guards, gap bytes and payload patterns survive reuse. The [shared-memory test](../tutorial/05_multiprocess_multithread.c) runs three processes with three threads each. Each worker writes and verifies its own pattern across 32 batches of 300 blocks. Run the suite with the commands in the [README](../README.md#7-reproduce-the-example).
