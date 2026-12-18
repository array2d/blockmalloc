#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include "blockmalloc/lock.h"
#include "blockmalloc/blockmalloc.h"

#define NUM_PROCESSES 4
#define BLOCKS_PER_PROCESS 500
#define POOL_SIZE (1024 * 1024 * 4)
#define BLOCK_SIZE 64

typedef struct {
    blockmalloc_mutex mutex;
    _Atomic uint32_t failed;
    _Atomic uint16_t first;
    _Atomic uint32_t second;
    _Atomic uint64_t third;
    blocks_meta_t metadata;
    uint8_t storage[POOL_SIZE];
} shared_pool;

static void unexpected_wait(void *state) {
    (void)state;
    abort();
}

static void check_shared_locks(shared_pool *locks) {
    atomic_init(&locks->first, UINT16_C(0x8002));
    atomic_init(&locks->second, UINT32_C(0x80000002));
    atomic_init(&locks->third, UINT64_C(0x8000000000000002));
    blockmalloc_mutex_lock(&locks->mutex, &locks->failed);
    uint64_t first = blockmalloc_bit_lock(&locks->first, unexpected_wait, NULL);
    uint64_t second = blockmalloc_bit_lock(&locks->second, unexpected_wait, NULL);
    uint64_t third = blockmalloc_bit_lock(&locks->third, unexpected_wait, NULL);
    pid_t child = fork();
    if (child < 0) abort();
    if (!child) {
        uint64_t value;
        _exit(blockmalloc_mutex_try_lock(&locks->mutex, &locks->failed) ||
              blockmalloc_bit_try_lock(&locks->first, &value) ||
              blockmalloc_bit_try_lock(&locks->second, &value) ||
              blockmalloc_bit_try_lock(&locks->third, &value));
    }
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status)) abort();
    blockmalloc_bit_unlock(&locks->first, first | 5);
    blockmalloc_bit_unlock(&locks->second, second | 5);
    blockmalloc_bit_unlock(&locks->third, third | 5);
    blockmalloc_mutex_unlock(&locks->mutex);
    if (locks->first != UINT16_C(0x8006) || locks->second != UINT32_C(0x80000006) ||
        locks->third != UINT64_C(0x8000000000000006) ||
        !blockmalloc_mutex_try_lock(&locks->mutex, &locks->failed)) abort();
    blockmalloc_mutex_unlock(&locks->mutex);
}

int main() {
    shared_pool *pool = mmap(NULL, sizeof(*pool),
        PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (pool == MAP_FAILED || blockmalloc_mutex_initialize(&pool->mutex)) abort();
    atomic_init(&pool->failed, 0);
    check_shared_locks(pool);
    blocks_meta_t *metadata = &pool->metadata;
    if (blocks_init_with_lock(metadata, POOL_SIZE, BLOCK_SIZE, BLOCKMALLOC_CALLER_LOCK)) abort();

    for (int p = 0; p < NUM_PROCESSES; p++) {
        pid_t pid = fork();
        if (pid == 0) {
            int64_t indices[BLOCKS_PER_PROCESS];
            blockmalloc_mutex_lock(&pool->mutex, &pool->failed);
            for (int position = 0; position < BLOCKS_PER_PROCESS; ++position)
                indices[position] = blocks_alloc(metadata, pool->storage);
            blockmalloc_mutex_unlock(&pool->mutex);
            for (int position = 0; position < BLOCKS_PER_PROCESS; ++position)
                if (indices[position] < 0) _exit(1);
            blockmalloc_mutex_lock(&pool->mutex, &pool->failed);
            for (int position = 0; position < BLOCKS_PER_PROCESS; ++position)
                blocks_free(metadata, pool->storage, indices[position]);
            blockmalloc_mutex_unlock(&pool->mutex);
            _exit(0);
        } else if (pid < 0) {
            perror("fork");
            return 1;
        }
    }

    int ok = 1;
    for (int i = 0; i < NUM_PROCESSES; i++) {
        int status;
        if (wait(&status) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) ok = 0;
    }

    printf("multiprocess: used=%zu malloc=%zu\n",
           (size_t)metadata->used_blocks, (size_t)metadata->malloc_blocks);

    ok = ok && (metadata->used_blocks == 0);
    blockmalloc_mutex_destroy(&pool->mutex);
    munmap(pool, sizeof(*pool));
    return ok ? 0 : 1;
}
