#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include "blockmalloc/blockmalloc.h"

#define NUM_PROCESSES 3
#define NUM_THREADS 3
#define BLOCKS_PER_THREAD 300
#define POOL_SIZE (1024 * 1024 * 4)
#define BLOCK_SIZE 64

static blocks_meta_t *meta;
static uint8_t *pool;

static void *exercise_shared_pool(void *argument)
{
    const uint8_t owner = *(uint8_t *)argument;
    int64_t indices[BLOCKS_PER_THREAD];
    for (int round = 0; round < 32; ++round) {
        for (int position = 0; position < BLOCKS_PER_THREAD; ++position) {
            int64_t index = blocks_alloc(meta, pool);
            if (index < 0)
                _exit(1);
            indices[position] = index;
            memset(pool + block_payload_offset(meta, index), owner, BLOCK_SIZE);
        }
        for (int position = 0; position < BLOCKS_PER_THREAD; ++position) {
            uint8_t *payload = pool + block_payload_offset(meta, indices[position]);
            for (int byte = 0; byte < BLOCK_SIZE; ++byte)
                if (payload[byte] != owner)
                    _exit(1);
            blocks_free(meta, pool, indices[position]);
        }
    }
    return NULL;
}

int main() {
    meta = mmap(NULL, sizeof(blocks_meta_t),
        PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    pool = mmap(NULL, POOL_SIZE,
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
            pthread_t threads[NUM_THREADS];
            uint8_t owners[NUM_THREADS];
            for (int worker = 0; worker < NUM_THREADS; ++worker) {
                owners[worker] = p * NUM_THREADS + worker + 1;
                if (pthread_create(&threads[worker], NULL, exercise_shared_pool, &owners[worker]))
                    _exit(1);
            }
            for (int worker = 0; worker < NUM_THREADS; ++worker)
                if (pthread_join(threads[worker], NULL))
                    _exit(1);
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

    printf("multiprocess+multithread: used=%zu malloc=%zu\n",
           (size_t)meta->used_blocks, (size_t)meta->malloc_blocks);

    ok = ok && (meta->used_blocks == 0);
    munmap(meta, sizeof(blocks_meta_t));
    munmap(pool, POOL_SIZE);
    return ok ? 0 : 1;
}
