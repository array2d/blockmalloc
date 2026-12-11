#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "blockmalloc/blockmalloc.h"

static void expect_value(const char *operation, int64_t actual, int64_t expected)
{
    if (actual == expected)
        return;
    fprintf(stderr, "%s: expected %" PRId64 ", got %" PRId64 "\n",
            operation, expected, actual);
    exit(EXIT_FAILURE);
}

int main(void)
{
    const uint64_t payload_size = 64;
    const uint64_t pool_size = 4096;
    const int64_t expected_capacity = 62;
    uint8_t pool[4096];
    blocks_meta_t metadata;

    expect_value("initialize pool", blocks_init(&metadata, pool_size, payload_size), 0);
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
    return EXIT_SUCCESS;
}
