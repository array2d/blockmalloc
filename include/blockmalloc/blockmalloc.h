/* 信任传播签名 miaobyte 2026/12/11 传播信任级别：高
 * blockmalloc is a fixed-size memory block allocator written in C11.
 * It supports concurrent use by threads and by processes sharing the pool.
 *
 * The pool metadata (blocks_meta_t) is separate from the contiguous block
 * storage.
 * Initialization selects a 2-, 4-, or 8-byte header based on pool capacity.
 * Freed blocks form a singly linked list. A link value of -1 marks its end.
 *
 * Include <blockmalloc/blockmalloc.h> and link with -lblockmalloc, or define
 * BLOCKMALLOC_IMPLEMENTATION before including this header in exactly one
 * C source file.
 */

#ifndef BLOCKMALLOC_H
#define BLOCKMALLOC_H

#include <stddef.h>
#include <stdint.h>

#define BLOCKMALLOC_INTERNAL_LOCK 1
#define BLOCKMALLOC_CALLER_LOCK 2

typedef struct {
    uint64_t total_size;
    uint64_t block_size;
    uint64_t capacity;
    uint8_t  sizeof_block_head;
    uint8_t  lock_mode;
    uint64_t malloc_blocks;
    uint64_t used_blocks;
    int64_t  free_next_id;
    int64_t  lock;
} blocks_meta_t;

int     blocks_init(blocks_meta_t *metadata, uint64_t total_size, uint64_t block_size);
int     blocks_init_with_lock(blocks_meta_t *metadata, uint64_t total_size, uint64_t block_size,
                              unsigned int lock_mode);
int64_t blocks_alloc(blocks_meta_t *metadata, void *block_start);
void    blocks_free(blocks_meta_t *metadata, void *block_start, uint64_t block_identifier);

int64_t blockid_byblockoffset(const blocks_meta_t *meta, uint64_t block_offset);
int64_t blockid_bydataoffset(const blocks_meta_t *meta, uint64_t data_offset);

static inline uint64_t block_payload_offset(const blocks_meta_t *metadata, uint64_t block_identifier)
{
    return metadata->total_size - (metadata->capacity - block_identifier) * metadata->block_size;
}

#ifdef BLOCKMALLOC_IMPLEMENTATION

#include "lock.h"

#include <stdio.h>
#include <stdlib.h>

#if defined(ENABLE_LOG) && defined(PLATFORM_LOG)
    #include <inttypes.h>
    #define BLOCKMALLOC_LOG(...) PLATFORM_LOG("[blockmalloc] " __VA_ARGS__)
#else
    #define BLOCKMALLOC_LOG(...) ((void)0)
#endif

#ifdef _MSC_VER
#pragma pack(push, 1)
#endif

typedef struct
{
    uint8_t used : 1;
    uint8_t has_next_free : 1;
    uint16_t next_free_id : 14;
}
#ifdef __GNUC__
__attribute__((packed))
#endif
block16_t;

typedef struct
{
    uint8_t used : 1;
    uint8_t has_next_free : 1;
    uint32_t next_free_id : 30;
}
#ifdef __GNUC__
__attribute__((packed))
#endif
block32_t;

typedef struct
{
    uint8_t used : 1;
    uint8_t has_next_free : 1;
    uint64_t next_free_id : 62;
}
#ifdef __GNUC__
__attribute__((packed))
#endif
block64_t;

#ifdef _MSC_VER
#pragma pack(pop)
#endif

static _Noreturn void blockmalloc_abort_invalid_header_width(
    const char *operation, unsigned int actual_width)
{
    fprintf(stderr,
            "blockmalloc: cannot %s block header: metadata specifies %u bytes; "
            "blocks_init only establishes widths of 2, 4, or 8 bytes. "
            "The allocator cannot determine the block header layout.\n",
            operation, actual_width);
    fflush(stderr);
    abort();
}

static inline void setblock_t(const blocks_meta_t *meta, void *block_ptr, uint8_t used, int64_t free_next_id)
{
    switch (meta->sizeof_block_head)
    {
    case 2:
    {
        block16_t *block = (block16_t *)block_ptr;
        block->used = used;
        block->has_next_free = (free_next_id != -1) ? 1 : 0;
        block->next_free_id = (free_next_id != -1) ? (uint16_t)free_next_id : 0;
        break;
    }
    case 4:
    {
        block32_t *block = (block32_t *)block_ptr;
        block->used = used;
        block->has_next_free = (free_next_id != -1) ? 1 : 0;
        block->next_free_id = (free_next_id != -1) ? (uint32_t)free_next_id : 0;
        break;
    }
    case 8:
    {
        block64_t *block = (block64_t *)block_ptr;
        block->used = used;
        block->has_next_free = (free_next_id != -1) ? 1 : 0;
        block->next_free_id = (free_next_id != -1) ? (uint64_t)free_next_id : 0;
        break;
    }
    default:
        blockmalloc_abort_invalid_header_width("write", meta->sizeof_block_head);
    }
}

static inline block64_t getblock_t(const blocks_meta_t *meta, void *block_ptr)
{
    switch (meta->sizeof_block_head)
    {
    case 2:
    {
        block16_t *block = (block16_t *)block_ptr;
        return (block64_t){
            .used = block->used,
            .has_next_free = block->has_next_free,
            .next_free_id = block->next_free_id,
        };
    }
    case 4:
    {
        block32_t *block = (block32_t *)block_ptr;
        return (block64_t){
            .used = block->used,
            .has_next_free = block->has_next_free,
            .next_free_id = block->next_free_id,
        };
    }
    case 8:
    {
        block64_t *block = (block64_t *)block_ptr;
        return (block64_t){
            .used = block->used,
            .has_next_free = block->has_next_free,
            .next_free_id = block->next_free_id,
        };
    }
    default:
        blockmalloc_abort_invalid_header_width("read", meta->sizeof_block_head);
    }
}

int blocks_init_with_lock(blocks_meta_t *metadata, uint64_t total_size, uint64_t block_size,
                          unsigned int lock_mode)
{
    if (metadata == NULL || block_size == 0 || block_size > UINT64_MAX - 8 || total_size > SIZE_MAX ||
        (lock_mode != BLOCKMALLOC_INTERNAL_LOCK && lock_mode != BLOCKMALLOC_CALLER_LOCK))
        return -1;

    const uint64_t provisional_capacity = total_size / (block_size + 2);
    const uint8_t header_width = provisional_capacity < (UINT64_C(1) << 13) ? 2 :
                                 provisional_capacity < (UINT64_C(1) << 29) ? 4 : 8;
    *metadata = (blocks_meta_t){
        .total_size = total_size,
        .block_size = block_size,
        .capacity = total_size / (block_size + header_width),
        .sizeof_block_head = header_width,
        .lock_mode = (uint8_t)lock_mode,
        .free_next_id = -1,
    };
    return 0;
}

int blocks_init(blocks_meta_t *metadata, uint64_t total_size, uint64_t block_size)
{
    return blocks_init_with_lock(metadata, total_size, block_size, BLOCKMALLOC_INTERNAL_LOCK);
}

static inline uint8_t *block_header(const blocks_meta_t *metadata, void *pool, uint64_t block_identifier)
{
    return (uint8_t *)pool + block_identifier * metadata->sizeof_block_head;
}

static inline int64_t block_index_at_offset(uint64_t offset, uint64_t width, uint64_t capacity)
{
    const uint64_t index = offset / width;
    return index < capacity && offset % width == 0 ? (int64_t)index : -1;
}

int64_t blockid_byblockoffset(const blocks_meta_t *metadata, uint64_t header_offset)
{
    return block_index_at_offset(header_offset, metadata->sizeof_block_head, metadata->capacity);
}

int64_t blockid_bydataoffset(const blocks_meta_t *metadata, uint64_t data_offset)
{
    const uint64_t first_payload = block_payload_offset(metadata, 0);
    if (data_offset < first_payload)
        return -1;
    return block_index_at_offset(data_offset - first_payload, metadata->block_size, metadata->capacity);
}

static inline int64_t blockmalloc_allocate_block(blocks_meta_t *metadata, void *block_start)
{
    uint64_t block_identifier;
    if (metadata->free_next_id == -1)
    {
        if (metadata->malloc_blocks == metadata->capacity)
            return -1;
        block_identifier = metadata->malloc_blocks++;
    }
    else
    {
        block_identifier = metadata->free_next_id;
        block64_t free_block = getblock_t(metadata, block_header(metadata, block_start, block_identifier));
        metadata->free_next_id = free_block.has_next_free ? (int64_t)free_block.next_free_id : -1;
    }
    setblock_t(metadata, block_header(metadata, block_start, block_identifier), 1, -1);
    metadata->used_blocks++;
    return block_identifier;
}

int64_t blocks_alloc(blocks_meta_t *metadata, void *block_start)
{
    if (metadata == NULL || block_start == NULL)
    {
        BLOCKMALLOC_LOG("[ERROR] metadata or block_start is NULL");
        return -1;
    }
    if (metadata->lock_mode == BLOCKMALLOC_CALLER_LOCK)
        return blockmalloc_allocate_block(metadata, block_start);
    blockmalloc_spin_lock(&metadata->lock);
    int64_t block_identifier = blockmalloc_allocate_block(metadata, block_start);
    blockmalloc_spin_unlock(&metadata->lock);
    return block_identifier;
}

static inline void blockmalloc_release_block(blocks_meta_t *metadata, void *block_start, uint64_t block_identifier)
{
    if (block_identifier >= metadata->malloc_blocks)
    {
        BLOCKMALLOC_LOG("[ERROR] block id %" PRIu64 " out of range", block_identifier);
        return;
    }
    uint8_t *header = block_header(metadata, block_start, block_identifier);
    if (getblock_t(metadata, header).used)
    {
        setblock_t(metadata, header, 0, metadata->free_next_id);
        metadata->free_next_id = block_identifier;
        metadata->used_blocks--;
    }
}

void blocks_free(blocks_meta_t *metadata, void *block_start, uint64_t block_identifier)
{
    if (metadata == NULL || block_start == NULL)
    {
        BLOCKMALLOC_LOG("[ERROR] metadata or block_start is NULL");
        return;
    }
    if (metadata->lock_mode == BLOCKMALLOC_CALLER_LOCK)
    {
        blockmalloc_release_block(metadata, block_start, block_identifier);
        return;
    }
    blockmalloc_spin_lock(&metadata->lock);
    blockmalloc_release_block(metadata, block_start, block_identifier);
    blockmalloc_spin_unlock(&metadata->lock);
}

#endif
#endif
