# blockmalloc

[![Build and test](https://github.com/array2d/blockmalloc/actions/workflows/libblock_malloc.yml/badge.svg)](https://github.com/array2d/blockmalloc/actions/workflows/libblock_malloc.yml) · [C11 implementation](include/blockmalloc/blockmalloc.h) · [Examples](tutorial/) · [Benchmarks](benchmark/layout-comparison.md) · [MIT license](LICENSE)

**Separating headers and payloads in a fixed-capacity C11 allocator**

**Abstract.** A block allocator can spend much of its time fetching cache lines that contain only a few bytes of bookkeeping. blockmalloc groups all headers at the front of the pool and stores payloads in a contiguous array at the back. On one Ubuntu host, shuffled reuse in a 64 MiB pool rose from 10.01 to 47.51 million release/allocation pairs per second for 64-byte payloads. Four threads sharing a smaller pool saw a lower median and wide variation (Figure 4).

## 1. What does the allocator need to touch?

Consider a 4096-byte pool with 64-byte payloads and 2-byte headers. In the [previous implementation](https://github.com/array2d/blockmalloc/blob/b13c2d2d3608f3d4094bb56cc79628e26e2af406/include/blockmalloc/blockmalloc.h), each header immediately preceded its payload. Successive headers were 66 bytes apart. With a 64-byte-aligned base and 64-byte cache lines, visiting all 62 headers touched 62 distinct cache lines.

The same headers fit in 124 consecutive bytes, or two cache lines. Placing the payload array against the other end of the pool leaves four spare bytes in the middle. Every payload in this example now occupies exactly one cache line. The number of blocks stays the same.

## 2. Layout and address calculation

The caller supplies a contiguous pool and a separate [metadata record](include/blockmalloc/blockmalloc.h#L24-L34), `blocks_meta_t`. Initialization writes only the record. Allocation returns a zero-based index that selects one entry in each array.

![Headers occupy bytes 0 through 123. Four unused bytes separate them from the payload array, which starts at byte 128. Index 17 maps to offsets 34 and 1216.](doc/pool-layout.svg)

**Figure 1. A 4096-byte pool holds 62 blocks and leaves 4 bytes between the arrays.** The drawing expands the headers and the gap for clarity. [Figure source](doc/pool-layout.tex) · [Layout test](tutorial/02_alloc_max.c)

Let $T$ be the pool size, $P$ the positive payload size, and $H$ the chosen header width, all in bytes. The capacity $C=\lfloor T/(P+H)\rfloor$ fixes the start of the payload array at $D=T-CP$. For each index $0\le i<C$, the byte offsets are

$$
\begin{aligned}
\mathrm{header}(i) &= iH, \\
\mathrm{payload}(i) &= D+iP.
\end{aligned}
$$

The arrays never overlap. Their combined length $C(P+H)$ cannot exceed $T$, and the gap is exactly the remainder of the division.

Block 17 has its header at $17 \times 2 = 34$ and its payload at $128 + 17 \times 64 = 1216$. The final payload ends exactly at the pool boundary. A 64-byte-aligned pool end and a 64-byte payload size align every payload to a 64-byte boundary.

Use [`block_payload_offset`](include/blockmalloc/blockmalloc.h#L45-L48) with a valid index. The [inverse functions](include/blockmalloc/blockmalloc.h#L223-L234) `blockid_byblockoffset` and `blockid_bydataoffset` accept only exact starts in the corresponding array. They return `-1` for other offsets, including the gap. They do not test whether a block is live.

## 3. Allocation and release

Three fields describe the state of a pool. `malloc_blocks` counts distinct blocks issued since initialization, `used_blocks` counts live blocks, and `free_next_id` identifies the first released block available for reuse.

![After blocks 1 and 3 are released in that order, allocation returns 3, then 1, then the untouched block 4.](doc/block-reuse.svg)

**Figure 2. The last block released is the first one reused.** Each row shows the state after one step. Each colored column tracks one physical block. [Figure source](doc/block-reuse.tex)

**[Release block 3](include/blockmalloc/blockmalloc.h#L271-L302).** Block 1 is already free. The allocator writes 1 into the header of block 3, makes 3 the new head and reduces the live count from three to two.

![One call to blocks_free adds block 3 ahead of block 1. The blue arrow tracks the list head and the copper arrow tracks the link stored in header 3.](doc/gif/free.gif)

**[Allocate one block](include/blockmalloc/blockmalloc.h#L236-L269).** The allocator reads the link from header 3, restores 1 as the head and returns index 3. Block 4 remains untouched.

![One call to blocks_alloc reuses block 3, restoring three live blocks. The issued count stays at four.](doc/gif/malloc.gif)

Both calls change metadata and the two-byte header at offset 6. The payload at offsets 320–383 stays unchanged. The rows in the animations align entries by index. Figure 1 shows their physical layout. [Animation source](doc/gif/generate.py)

The metadata uses `-1` for an empty list. Inside each [packed header](include/blockmalloc/blockmalloc.h#L64-L103), `has_next_free` distinguishes the end of the list from a valid link to block 0. The allocator advances `malloc_blocks` only when the list is empty. Once every block has been issued and the list is empty, `blocks_alloc` returns `-1`.

At the end of each operation, the counters and the length of the free list satisfy two identities.

$$
\begin{aligned}
\mathrm{issued} &= \mathrm{live}+\mathrm{free}, \\
\mathrm{capacity} &= \mathrm{issued}+\mathrm{untouched}.
\end{aligned}
$$

## 4. Capacity at header-width transitions

To choose $H$, [initialization](include/blockmalloc/blockmalloc.h#L186-L210) first estimates the block count using the smallest header, $N=\lfloor T/(P+2)\rfloor$. It selects one header width for the entire pool. The actual capacity is $C=\lfloor T/(P+H)\rfloor$.

| Provisional count $N$ | Header $H$ | Bits for the next free index |
|---:|---:|---:|
| 0 to 8,191 | 2 bytes | 14 |
| 8,192 to 536,870,911 | 4 bytes | 30 |
| 536,870,912 and above | 8 bytes | 62 |

![Capacity drops from 8191 blocks at 540671 bytes to 7951 blocks at 540672 bytes, then rises again.](doc/header-transition.svg)

**Figure 3. One extra byte costs 240 blocks at the first transition.** The points show capacities derived for 64-byte payloads. Lines connect samples. The dashed arrow marks the width change between two adjacent pool sizes. [Figure source](doc/header-transition.tex)

A 540,671-byte pool holds 8,191 blocks at 66 bytes each. At 540,672 bytes, the provisional count reaches 8,192, so each block now costs 68 bytes and only 7,951 blocks fit. To provision 8,192 blocks, reserve $8192 \times 68 = 557056$ bytes. The metadata record occupies separate storage.

## 5. Evaluation

We compared the split implementation with the preceding main branch and the published v0.1.5 release. The [benchmark](benchmark/layout-benchmark.c) starts with a full pool, releases blocks in order or in a fixed permutation, then checks that every allocation returns the expected index. The write variant fills each payload after allocation. One pair comprises one release and one allocation.

![Shuffled throughput increased from 10.01 to 47.51 million pairs per second. The four-thread median fell from 4.34 to 4.14 million.](doc/layout-throughput.svg)

**Figure 4. The largest gain among these cases came from shuffled reuse without payload writes.** Bars show medians of nine runs on an Intel Core i9-9900KF with Ubuntu 22.04.5 and GCC 11.4.0. The top three rows use one thread and a 64 MiB pool. The bottom row uses four threads writing batches of 32 blocks in one 256 KiB pool. All four cases use 64-byte payloads. [Figure source](doc/layout-throughput.tex) · [All 13 workloads and quartiles](benchmark/layout-comparison.md) · [Raw measurements](benchmark/layout-samples.csv)

**Locality.** The 64 MiB pool holds 986,895 four-byte headers. Grouped together, they occupy less than 4 MiB of the processor's 16 MiB last-level cache. The shuffled result is consistent with a smaller working set. We did not measure cache misses, and the new implementation also caches capacity and changes the metadata record from 48 to 64 bytes on this host.

**Contention.** In the four-thread case the median fell by 4.6% relative to the preceding main branch. The middle half of the runs spanned 4.26–5.10 million pairs per second before the change and 3.71–6.39 million after it. Those ranges overlap, and the measurement includes thread startup. This run provides no evidence of a reliable gain under contention.

## 6. Migration and limits

**Upgrading from 0.1.x to 0.2.0.** Rebuild callers and recreate pools from their logical data. The metadata record and in-pool format both changed. Replace interleaved address calculations with `block_payload_offset`. Pool size, payload size, header width and capacity are fixed at initialization. To resize, create a new pool and migrate live objects.

- **Shared memory.** Processes must share both the metadata and the byte pool. Each process computes addresses relative to its own mapping, as in the [multiprocess example](tutorial/04_multiprocess.c). A process that exits while holding the internal spin lock can leave the pool locked.
- **Object lifetime.** A released index can immediately refer to another allocation. Payload bytes are neither cleared nor automatically aligned for arbitrary C types. Use byte operations or copy into an aligned object.

### Choose who locks each pool

Version 0.2.2 records one lock mode per pool at initialization. The two modes can coexist in one process. Keep the mode fixed for the lifetime of the pool. When upgrading, recreate shared pools with the new initializer before attaching any processes. Older pools have no defined lock mode.

- `blocks_init(&metadata, size, width)` uses `BLOCKMALLOC_INTERNAL_LOCK`. Each call to `blocks_alloc` or `blocks_free` acquires and releases the pool's [spin lock](include/blockmalloc/lock.h#L21-L38).
- `blocks_init_with_lock(&metadata, size, width, BLOCKMALLOC_CALLER_LOCK)` leaves the spin lock untouched. The caller must serialize every allocation and release on that pool across all threads and processes. The [multiprocess example](tutorial/04_multiprocess.c) takes one shared mutex for each batch of 500 operations.

`blocks_init_with_lock` accepts exactly one of the two mode constants and returns `-1` for any other value. Both modes leave payload synchronization to the caller.

### Shared lock operations

Keep [blockmalloc.h](include/blockmalloc/blockmalloc.h) and [lock.h](include/blockmalloc/lock.h) together. Code that only needs synchronization can include `<blockmalloc/lock.h>` on its own. All lock operations are inline and require no allocator library.

- **Bitmap lock.** Reserve bit zero of a shared, lock-free atomic word of 16, 32 or 64 bits. `blockmalloc_bit_try_lock` reports success and returns the previous word through its output pointer. `blockmalloc_bit_lock` waits and returns the previous word. Supply an owner check and its context for every 4,096 unsuccessful attempts. `blockmalloc_bit_unlock` publishes the caller's updated word with bit zero cleared.
- **Process-shared mutex.** Use C11 with `-pthread -D_POSIX_C_SOURCE=200809L`. Initialize a `blockmalloc_mutex` once in shared memory with `blockmalloc_mutex_initialize`. Pass the same shared, initially zero `_Atomic uint32_t` failure flag to `blockmalloc_mutex_lock` and `blockmalloc_mutex_try_lock` for all locks protecting one arena. A busy try returns false. Linux owner death marks the arena failed and aborts the caller. Unlock with `blockmalloc_mutex_unlock` and call `blockmalloc_mutex_destroy` after all users stop.
- **Spin lock.** Initialize an aligned `int64_t` to zero and pair `blockmalloc_spin_lock` with `blockmalloc_spin_unlock`. This lock does not detect owner death.

## 7. Reproduce the example

The allocator has no external dependencies. The example fills the pool, writes one byte per payload and checks that block 17 retains that byte across release and reuse.

Define `BLOCKMALLOC_IMPLEMENTATION` in one C source file, or link the [shared library](src/blockmalloc.c) and omit the definition. Save the following as `example.c`.

```c
#define BLOCKMALLOC_IMPLEMENTATION
#include <blockmalloc/blockmalloc.h>
#include <stdio.h>

int main(void)
{
    uint8_t pool[4096];
    blocks_meta_t metadata;
    if (blocks_init(&metadata, sizeof pool, 64) != 0)
        return 1;

    for (uint64_t index = 0; index < metadata.capacity; ++index) {
        if (blocks_alloc(&metadata, pool) != (int64_t)index)
            return 1;
        pool[block_payload_offset(&metadata, index)] = (uint8_t)index;
    }
    uint64_t capacity = metadata.used_blocks;
    blocks_free(&metadata, pool, 17);
    int64_t reused = blocks_alloc(&metadata, pool);
    printf("capacity = %llu, reused = %lld\n",
           (unsigned long long)capacity, (long long)reused);
    return capacity != 62 || reused != 17 || pool[block_payload_offset(&metadata, 17)] != 17;
}
```

```sh
cc -std=c11 -Iinclude example.c -o example
./example
```

Expected output is `capacity = 62, reused = 17`. The [capacity test](tutorial/02_alloc_max.c) also checks exhaustion after reuse and both header-width transitions.

<details>
<summary>Build the shared library and run all five tests</summary>

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

</details>

<details>
<summary>Regenerate the two animations</summary>

Run the generator from the repository root with Python 3.9 or later and Pillow. It uses Arial on macOS and DejaVu Sans on Linux.

```sh
python3 doc/gif/generate.py
```

</details>

<details>
<summary>Reuse the figures in LaTeX or regenerate them for GitHub</summary>

Load `\usepackage{tikz}` and `\usepackage{graphicx}` in the preamble. Each [source file](doc/) contains a TikZ picture. For example, use `\resizebox{\linewidth}{!}{\input{doc/pool-layout.tex}}` inside a figure environment.

To rebuild the vector images, run these commands from the repository root with Node.js installed. The [renderer](doc/render-figures.cjs) converts the lettering to paths so readers need no TeX fonts.

```sh
npm install --prefix build/figures --no-save --package-lock=false node-tikzjax@1.0.5 @resvg/resvg-js@2.6.2 svgo@3.3.5
NODE_PATH="$PWD/build/figures/node_modules" node doc/render-figures.cjs
```

</details>
