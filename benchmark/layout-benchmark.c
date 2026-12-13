#define _POSIX_C_SOURCE 200809L
#include <blockmalloc/blockmalloc.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static blocks_meta_t metadata;
static uint8_t *pool;
static uint32_t *order;

static uint64_t nanoseconds(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        abort();
    return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static uint8_t *payload(uint64_t index)
{
#ifdef INTERLEAVED
    return pool + index * (metadata.block_size + metadata.sizeof_block_head) + metadata.sizeof_block_head;
#else
    return pool + block_payload_offset(&metadata, index);
#endif
}

static void shuffle(uint32_t count)
{
    uint32_t state = 20261213;
    while (count > 1) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        uint32_t position = state % count;
        uint32_t saved = order[position];
        order[position] = order[--count];
        order[count] = saved;
    }
}

static void recycle(uint32_t count, int write_payload)
{
    for (uint32_t index = 0; index < count; ++index)
        blocks_free(&metadata, pool, order[index]);
    while (count) {
        int64_t index = blocks_alloc(&metadata, pool);
        if (index != order[--count])
            abort();
        if (write_payload)
            memset(payload(index), 0x5a, metadata.block_size);
    }
}

enum { workers = 4, batch = 32, rounds = 2048 };

static void *churn(void *unused)
{
    (void)unused;
    for (int round = 0; round < rounds; ++round) {
        int64_t indices[batch];
        for (int position = 0; position < batch; ++position) {
            indices[position] = blocks_alloc(&metadata, pool);
            if (indices[position] < 0)
                abort();
            memset(payload(indices[position]), 0x5a, metadata.block_size);
        }
        for (int position = 0; position < batch; ++position)
            blocks_free(&metadata, pool, indices[position]);
    }
    return NULL;
}

static void concurrent(void)
{
    pthread_t threads[workers];
    for (int worker = 0; worker < workers; ++worker)
        if (pthread_create(&threads[worker], NULL, churn, NULL))
            abort();
    for (int worker = 0; worker < workers; ++worker)
        if (pthread_join(threads[worker], NULL))
            abort();
    if (metadata.used_blocks)
        abort();
}

static void measure(uint32_t size, uint32_t width)
{
    if (blocks_init(&metadata, size, width))
        abort();
    uint32_t count = size / (width + metadata.sizeof_block_head);
    uint32_t repetitions = 1 + 1000000 / count;
    pool = aligned_alloc(4096, size);
    order = malloc(count * sizeof(*order));
    if (!pool || !order)
        abort();
    memset(pool, 0, size);
    for (uint32_t index = 0; index < count; ++index) {
        order[index] = index;
        if (blocks_alloc(&metadata, pool) != index)
            abort();
    }
    if (blocks_alloc(&metadata, pool) != -1)
        abort();
    const char *names[] = {"ordered", "shuffled", "shuffled-write"};
    for (int mode = 0; mode < 3; ++mode) {
        if (mode == 1)
            shuffle(count);
        recycle(count, mode == 2);
        uint64_t start = nanoseconds();
        for (uint32_t repeat = 0; repeat < repetitions; ++repeat)
            recycle(count, mode == 2);
        uint64_t elapsed = nanoseconds() - start;
        if (metadata.used_blocks != count)
            abort();
        printf("%u,%u,%s,%u,%" PRIu64 "\n", size, width, names[mode], repetitions * count, elapsed);
    }
    for (uint32_t index = 0; index < count; ++index) {
        if (payload(index)[0] != 0x5a || payload(index)[width - 1] != 0x5a)
            abort();
    }
    free(order);
    free(pool);
}

int main(void)
{
    measure(256 * 1024, 64);
    measure(32 * 1024 * 1024, 8);
    measure(64 * 1024 * 1024, 64);
    measure(64 * 1024 * 1024, 256);
    const uint32_t size = 256 * 1024;
    pool = aligned_alloc(4096, size);
    if (!pool || blocks_init(&metadata, size, 64))
        abort();
    concurrent();
    uint64_t start = nanoseconds();
    concurrent();
    printf("%u,64,concurrent-write,%u,%" PRIu64 "\n", size, workers * batch * rounds, nanoseconds() - start);
    free(pool);
}
