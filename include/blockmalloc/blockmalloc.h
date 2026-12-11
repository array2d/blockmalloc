/* 信任传播签名 miaobyte 2026/12/11 传播信任级别：高
 * blockmalloc is a fixed-size memory block allocator written in C11.
 * It supports concurrent use by threads and by processes sharing the pool.
 *
 * The pool metadata (blocks_meta_t) is separate from the contiguous block
 * storage. Each block consists of a header followed by its payload.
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

typedef struct {
    uint64_t total_size;
    uint64_t block_size;
    uint8_t  sizeof_block_head:4;
    uint64_t malloc_blocks:60;
    uint64_t used_blocks;
    int64_t  free_next_id;
    int64_t  lock;
} blocks_meta_t;

int     blocks_init(blocks_meta_t *meta, uint64_t total_size, uint64_t block_size);
int64_t blocks_alloc(blocks_meta_t *meta, void *block_start);
void    blocks_free(blocks_meta_t *meta, void *block_start, uint64_t block_id);

int64_t blockid_byblockoffset(const blocks_meta_t *meta, uint64_t block_offset);
int64_t blockid_bydataoffset(const blocks_meta_t *meta, uint64_t data_offset);

#ifdef BLOCKMALLOC_IMPLEMENTATION

#include <stdio.h>
#include <stdlib.h>

#ifdef ENABLE_LOG
    #ifdef PLATFORM_LOG
        #define LOG(fmt, ...) PLATFORM_LOG("[blockmalloc] " fmt, ##__VA_ARGS__)
    #else
        #define LOG(fmt, ...) ((void)0)
    #endif
#else
    #define LOG(fmt, ...) ((void)0)
#endif

#if defined(_MSC_VER)
#include <windows.h>
#include <intrin.h>
#endif

#if defined(__x86_64__) || defined(__i386__)
static inline void cpu_relax(void) { __asm__ __volatile__("pause" ::: "memory"); }
#elif defined(__aarch64__) || defined(__arm__)
static inline void cpu_relax(void) { __asm__ __volatile__("yield" ::: "memory"); }
#elif defined(_MSC_VER)
static inline void cpu_relax(void) { YieldProcessor(); }
#else
static inline void cpu_relax(void) { (void)0; }
#endif

#ifdef _MSC_VER
static inline int64_t spin_atomic_exchange(int64_t *ptr, int64_t val)
{

    return (int64_t)InterlockedExchange64((volatile LONG64 *)ptr, (LONG64)val);
}
static inline void spin_atomic_store(int64_t *ptr, int64_t val)
{

    InterlockedExchange64((volatile LONG64 *)ptr, (LONG64)val);
}
#else
static inline int64_t spin_atomic_exchange(int64_t *ptr, int64_t val)
{
    return __atomic_exchange_n((int64_t *)ptr, val, __ATOMIC_ACQ_REL);
}
static inline void spin_atomic_store(int64_t *ptr, int64_t val)
{
    __atomic_store_n((int64_t *)ptr, val, __ATOMIC_RELEASE);
}
#endif

static inline void spin_lock(int64_t *lock)
{
    while (spin_atomic_exchange(lock, 1))
    {
        cpu_relax();
    }
}

static inline void spin_unlock(int64_t *lock)
{
    spin_atomic_store(lock, 0);
}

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

static inline uint64_t blockmalloc_block_stride(const blocks_meta_t *metadata)
{
    return metadata->sizeof_block_head + metadata->block_size;
}

int blocks_init(blocks_meta_t *meta, const uint64_t total_size, const uint64_t block_size)
{
    if (meta == NULL || block_size > UINT64_MAX - 8)
    {
        LOG("[ERROR] invalid pool initialization");
        return -1;
    }
    *meta = (blocks_meta_t){
        .total_size = total_size,
        .block_size = block_size,
        .malloc_blocks = 0,
        .used_blocks = 0,
        .free_next_id = -1,
        .lock = 0,
    };
    uint64_t min_header_size = 2;
    uint64_t max_blocks = meta->total_size / (min_header_size + meta->block_size);
    if (max_blocks <= (32767ULL / 4ULL))
        meta->sizeof_block_head = 2;
    else if (max_blocks <= (2147483647ULL / 4ULL))
        meta->sizeof_block_head = 4;
    else
        meta->sizeof_block_head = 8;
    return 0;
}

static inline uint64_t blockmalloc_block_header_offset(
    const blocks_meta_t *metadata, uint64_t block_identifier)
{
    return block_identifier * blockmalloc_block_stride(metadata);
}

int64_t blockid_byblockoffset(const blocks_meta_t *metadata, uint64_t header_offset)
{
    const uint64_t stride = blockmalloc_block_stride(metadata);
    return header_offset % stride == 0 ? (int64_t)(header_offset / stride) : -1;
}

int64_t blockid_bydataoffset(const blocks_meta_t *metadata, uint64_t data_offset)
{
    if (data_offset < metadata->sizeof_block_head)
        return -1;
    return blockid_byblockoffset(metadata, data_offset - metadata->sizeof_block_head);
}

int64_t blocks_alloc(blocks_meta_t *meta, void *block_start)
{
    if (meta == NULL || block_start == NULL)
    {
        LOG("[ERROR] meta or block_start is NULL");
        return -1;
    }
    spin_lock(&meta->lock);
    uint64_t block_identifier;
    if (meta->free_next_id == -1)
    {
        if (meta->malloc_blocks >= meta->total_size / blockmalloc_block_stride(meta))
        {
            spin_unlock(&meta->lock);
            return -1;
        }
        block_identifier = meta->malloc_blocks++;
    }
    else
    {
        block_identifier = meta->free_next_id;
        block64_t free_block = getblock_t(
            meta, (uint8_t *)block_start + blockmalloc_block_header_offset(meta, block_identifier));
        meta->free_next_id = free_block.has_next_free ? (int64_t)free_block.next_free_id : -1;
    }
    setblock_t(meta, (uint8_t *)block_start + blockmalloc_block_header_offset(meta, block_identifier), 1, -1);
    meta->used_blocks++;
    spin_unlock(&meta->lock);
    return block_identifier;
}

void blocks_free(blocks_meta_t *meta, void *block_start, const uint64_t block_id)
{
    if (meta == NULL || block_start == NULL)
    {
        LOG("[ERROR] meta or block_start must not NULL");
        return;
    }
    spin_lock(&meta->lock);
    if (block_id >= meta->malloc_blocks)
    {
        LOG("[ERROR] block id %zu out of range", block_id);
        spin_unlock(&(meta->lock));
        return;
    }
    uint8_t *block_header = (uint8_t *)block_start +
                            blockmalloc_block_header_offset(meta, block_id);
    if (getblock_t(meta, block_header).used)
    {
        setblock_t(meta, block_header, 0, meta->free_next_id);
        meta->free_next_id = block_id;
        meta->used_blocks--;
    }
    spin_unlock(&meta->lock);
}

#endif
#endif
