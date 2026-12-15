#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
} shared_locks;

static void unexpected_wait(void *state) {
    (void)state;
    abort();
}

static void check_shared_locks(void) {
    shared_locks *locks = mmap(NULL, sizeof(*locks), PROT_READ | PROT_WRITE,
                               MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (locks == MAP_FAILED || blockmalloc_mutex_initialize(&locks->mutex)) abort();
    atomic_init(&locks->failed, 0);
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
    blockmalloc_mutex_destroy(&locks->mutex);
    munmap(locks, sizeof(*locks));
}

int main() {
    check_shared_locks();
    blocks_meta_t *meta = mmap(NULL, sizeof(blocks_meta_t),
        PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    uint8_t *pool = mmap(NULL, POOL_SIZE,
        PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);

    if (meta == MAP_FAILED || pool == MAP_FAILED) {
        perror("mmap");
        return 1;
    }
    memset(pool, 0, POOL_SIZE);
    blocks_init(meta, POOL_SIZE, BLOCK_SIZE);

    for (int p = 0; p < NUM_PROCESSES; p++) {
        pid_t pid = fork();
        if (pid == 0) {
            int64_t *ids = malloc(BLOCKS_PER_PROCESS * sizeof(int64_t));

            for (int i = 0; i < BLOCKS_PER_PROCESS; i++) {
                ids[i] = blocks_alloc(meta, pool);
                if (ids[i] < 0) {
                    printf("[ERROR] process %d alloc failed at i=%d\n", getpid(), i);
                    free(ids);
                    _exit(1);
                }
            }
            for (int i = 0; i < BLOCKS_PER_PROCESS; i++) {
                blocks_free(meta, pool, ids[i]);
            }
            free(ids);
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
           (size_t)meta->used_blocks, (size_t)meta->malloc_blocks);

    ok = ok && (meta->used_blocks == 0);
    munmap(meta, sizeof(blocks_meta_t));
    munmap(pool, POOL_SIZE);
    return ok ? 0 : 1;
}
