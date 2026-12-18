#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blockmalloc/blockmalloc.h"
#include "blockmalloc/lock.h"

static void expect_value(const char *operation, int64_t actual, int64_t expected)
{
    if (actual == expected)
        return;
    fprintf(stderr, "%s: expected %" PRId64 ", got %" PRId64 "\n",
            operation, expected, actual);
    exit(EXIT_FAILURE);
}

static void check_pool_lock_modes(void)
{
    blocks_meta_t internal, caller;
    uint8_t internal_pool[66], caller_pool[66];
    expect_value("reject combined lock modes", blocks_init_with_lock(&caller, sizeof caller_pool, 64,
                 BLOCKMALLOC_INTERNAL_LOCK | BLOCKMALLOC_CALLER_LOCK), -1);
    expect_value("internal lock", blocks_init_with_lock(&internal, sizeof internal_pool, 64,
                 BLOCKMALLOC_INTERNAL_LOCK), 0);
    expect_value("caller lock", blocks_init_with_lock(&caller, sizeof caller_pool, 64,
                 BLOCKMALLOC_CALLER_LOCK), 0);
    blockmalloc_spin_lock(&caller.lock);
    expect_value("allocate under caller lock", blocks_alloc(&caller, caller_pool), 0);
    expect_value("allocate under internal lock", blocks_alloc(&internal, internal_pool), 0);
    expect_value("caller pool full", blocks_alloc(&caller, caller_pool), -1);
    blocks_free(&caller, caller_pool, 0);
    blocks_free(&internal, internal_pool, 0);
    expect_value("caller pool reuse", blocks_alloc(&caller, caller_pool), 0);
    expect_value("caller lock still held", caller.lock, 1);
    blockmalloc_spin_unlock(&caller.lock);
    expect_value("internal lock released", internal.lock, 0);
}

static void check_layout(uint64_t size, uint64_t payload_size, uint64_t header_width)
{
    const uint64_t capacity = size / (payload_size + header_width);
    const uint64_t first_payload = size - capacity * payload_size;
    blocks_meta_t metadata;
    expect_value("initialize", blocks_init(&metadata, size, payload_size), 0);
    expect_value("capacity", metadata.capacity, capacity);
    expect_value("header width", metadata.sizeof_block_head, header_width);
    uint8_t *storage = malloc(size + 2);
    if (!storage)
        exit(EXIT_FAILURE);
    memset(storage, 0xa5, size + 2);
    uint8_t *pool = storage + 1;
    for (uint64_t offset = 0; offset <= size; ++offset) {
        int64_t header = -1, payload = -1;
        if (offset < capacity * header_width && offset % header_width == 0)
            header = (int64_t)(offset / header_width);
        if (offset >= first_payload && offset < size && (offset - first_payload) % payload_size == 0)
            payload = (int64_t)((offset - first_payload) / payload_size);
        expect_value("header boundary", blockid_byblockoffset(&metadata, offset), header);
        expect_value("payload boundary", blockid_bydataoffset(&metadata, offset), payload);
    }
    for (uint64_t index = 0; index < capacity; ++index) {
        expect_value("allocate", blocks_alloc(&metadata, pool), index);
        expect_value("payload offset", block_payload_offset(&metadata, index), first_payload + index * payload_size);
        memset(pool + first_payload + index * payload_size, (uint8_t)index, payload_size);
    }
    expect_value("pool full", blocks_alloc(&metadata, pool), -1);
    for (uint64_t index = 0; index < capacity; ++index)
        blocks_free(&metadata, pool, index);
    expect_value("all released", metadata.used_blocks, 0);
    for (uint64_t remaining = capacity; remaining; --remaining)
        expect_value("reuse", blocks_alloc(&metadata, pool), remaining - 1);
    expect_value("list drained", metadata.free_next_id, -1);
    expect_value("pool full again", blocks_alloc(&metadata, pool), -1);
    for (uint64_t offset = capacity * header_width; offset < first_payload; ++offset)
        expect_value("gap untouched", pool[offset], 0xa5);
    for (uint64_t offset = first_payload; offset < size; ++offset)
        expect_value("payload unchanged", pool[offset], (uint8_t)((offset - first_payload) / payload_size));
    expect_value("leading guard", storage[0], 0xa5);
    expect_value("trailing guard", storage[size + 1], 0xa5);
    free(storage);
}

int main(void)
{
    check_pool_lock_modes();
    const uint64_t payload_size = 64;
    const uint64_t pool_size = 4096;
    const int64_t expected_capacity = 62;
    uint8_t pool[4096];
    blocks_meta_t metadata;

    expect_value("reject zero payload", blocks_init(&metadata, pool_size, 0), -1);
    expect_value("reject overflow", blocks_init(&metadata, pool_size, UINT64_MAX), -1);
    for (uint64_t width = 1; width <= 65; ++width)
        for (uint64_t size = 0; size <= 256; ++size)
            check_layout(size, width, 2);
    check_layout(pool_size, payload_size, 2);
    check_layout(8192 * 66 - 1, payload_size, 2);
    check_layout(8192 * 66, payload_size, 4);
    check_layout(1024 * 1024, 7, 4);

    expect_value("initialize pool", blocks_init(&metadata, pool_size, payload_size), 0);
    expect_value("default lock mode", metadata.lock_mode, BLOCKMALLOC_INTERNAL_LOCK);
    expect_value("small pool header width", metadata.sizeof_block_head, 2);
    for (int64_t block_identifier = 0; block_identifier < expected_capacity; ++block_identifier)
        expect_value("allocate block", blocks_alloc(&metadata, pool), block_identifier);
    expect_value("allocate beyond capacity", blocks_alloc(&metadata, pool), -1);

    const uint64_t released_block_identifier = 17;
    blocks_free(&metadata, pool, released_block_identifier);
    expect_value("reuse released block", blocks_alloc(&metadata, pool), released_block_identifier);
    expect_value("allocate beyond capacity after reuse", blocks_alloc(&metadata, pool), -1);

    const struct {
        uint64_t pool_size;
        int64_t expected_header_width;
    } header_width_boundaries[] = {
        {UINT64_C(8192) * 66 - 1, 2},
        {UINT64_C(8192) * 66, 4},
        {UINT64_C(536870912) * 66 - 1, 4},
        {UINT64_C(536870912) * 66, 8},
    };
    for (size_t boundary_index = 0;
         boundary_index < sizeof(header_width_boundaries) / sizeof(header_width_boundaries[0]);
         ++boundary_index)
    {
        expect_value("initialize header width boundary",
                     blocks_init(&metadata, header_width_boundaries[boundary_index].pool_size, payload_size),
                     0);
        expect_value("header width at pool size boundary", metadata.sizeof_block_head,
                     header_width_boundaries[boundary_index].expected_header_width);
    }
    expect_value("large capacity", metadata.capacity, UINT64_C(536870912) * 66 / 72);
    const uint64_t last = metadata.capacity - 1;
    expect_value("last wide header", blockid_byblockoffset(&metadata, last * 8), last);
    expect_value("last wide payload", blockid_bydataoffset(&metadata, metadata.total_size - payload_size), last);
    expect_value("past wide payload", blockid_bydataoffset(&metadata, UINT64_MAX), -1);
    expect_value("past wide header", blockid_byblockoffset(&metadata, UINT64_MAX), -1);
    return EXIT_SUCCESS;
}
