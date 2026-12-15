#ifndef BLOCKMALLOC_LOCK_H
#define BLOCKMALLOC_LOCK_H

#include <stdint.h>

#if defined(_MSC_VER)
#include <windows.h>
#include <intrin.h>
#endif

#if defined(__x86_64__) || defined(__i386__)
static inline void blockmalloc_processor_pause(void) { __asm__ __volatile__("pause" ::: "memory"); }
#elif defined(__aarch64__) || defined(__arm__)
static inline void blockmalloc_processor_pause(void) { __asm__ __volatile__("yield" ::: "memory"); }
#elif defined(_MSC_VER)
static inline void blockmalloc_processor_pause(void) { YieldProcessor(); }
#else
static inline void blockmalloc_processor_pause(void) { (void)0; }
#endif

static inline void blockmalloc_spin_lock(int64_t *lock)
{
#ifdef _MSC_VER
    while (InterlockedExchange64((volatile LONG64 *)lock, 1))
#else
    while (__atomic_exchange_n(lock, 1, __ATOMIC_ACQ_REL))
#endif
        blockmalloc_processor_pause();
}

static inline void blockmalloc_spin_unlock(int64_t *lock)
{
#ifdef _MSC_VER
    InterlockedExchange64((volatile LONG64 *)lock, 0);
#else
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
#endif
}

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_ATOMICS__)

#include <stdatomic.h>
#include <stdbool.h>

#if defined(__APPLE__) || (defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200809L)

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef pthread_mutex_t blockmalloc_mutex;

static inline int blockmalloc_mutex_initialize(blockmalloc_mutex *lock)
{
    pthread_mutexattr_t attributes;
    int error = pthread_mutexattr_init(&attributes);
    if (error) return error;
    error = pthread_mutexattr_setpshared(&attributes, PTHREAD_PROCESS_SHARED);
#ifdef __linux__
    if (!error) error = pthread_mutexattr_setrobust(&attributes, PTHREAD_MUTEX_ROBUST);
#endif
    if (!error) error = pthread_mutex_init(lock, &attributes);
    pthread_mutexattr_destroy(&attributes);
    return error;
}

static inline _Noreturn void blockmalloc_lock_failure(int error)
{
    fprintf(stderr, "blockmalloc: shared allocator state cannot be trusted (%s). "
                    "Stop users and rebuild from a consistent source.\n", strerror(error));
    abort();
}

static inline void blockmalloc_mutex_destroy(blockmalloc_mutex *lock)
{
    int error = pthread_mutex_destroy(lock);
    if (error) blockmalloc_lock_failure(error);
}

static inline void blockmalloc_mutex_acquired(blockmalloc_mutex *lock, _Atomic uint32_t *failed, int error)
{
    if (error) {
        atomic_store(failed, 1);
#ifdef __linux__
        if (error == EOWNERDEAD) pthread_mutex_unlock(lock);
#else
        (void)lock;
#endif
        blockmalloc_lock_failure(error);
    }
    if (atomic_load_explicit(failed, memory_order_relaxed)) blockmalloc_lock_failure(EIO);
}

static inline bool blockmalloc_mutex_try_lock(blockmalloc_mutex *lock, _Atomic uint32_t *failed)
{
    int error = pthread_mutex_trylock(lock);
    if (error == EBUSY) return false;
    blockmalloc_mutex_acquired(lock, failed, error);
    return true;
}

static inline void blockmalloc_mutex_lock(blockmalloc_mutex *lock, _Atomic uint32_t *failed)
{
    blockmalloc_mutex_acquired(lock, failed, pthread_mutex_lock(lock));
}

static inline void blockmalloc_mutex_unlock(blockmalloc_mutex *lock)
{
    int error = pthread_mutex_unlock(lock);
    if (error) blockmalloc_lock_failure(error);
}

#endif

static inline void blockmalloc_lock_wait(unsigned attempt, void (*check_owners)(void *), void *state)
{
    if (attempt % 4096 == 0) check_owners(state);
    blockmalloc_processor_pause();
}

#define BLOCKMALLOC_DEFINE_BIT_LOCK(width) \
static inline bool blockmalloc_bit_try_lock_##width(_Atomic uint##width##_t *word, uint64_t *value) \
{ \
    uint##width##_t previous = atomic_load_explicit(word, memory_order_relaxed); \
    *value = previous; \
    return !(previous & 1) && atomic_compare_exchange_strong_explicit(word, &previous, previous | 1, \
        memory_order_acquire, memory_order_relaxed); \
} \
static inline uint64_t blockmalloc_bit_lock_##width(_Atomic uint##width##_t *word, \
        void (*check_owners)(void *), void *state) \
{ \
    uint64_t value; \
    for (unsigned attempt = 1; !blockmalloc_bit_try_lock_##width(word, &value); ++attempt) \
        blockmalloc_lock_wait(attempt, check_owners, state); \
    return value; \
}

BLOCKMALLOC_DEFINE_BIT_LOCK(16)
BLOCKMALLOC_DEFINE_BIT_LOCK(32)
BLOCKMALLOC_DEFINE_BIT_LOCK(64)
#undef BLOCKMALLOC_DEFINE_BIT_LOCK

#define BLOCKMALLOC_BIT_OPERATION(operation, word) _Generic((word), \
    _Atomic uint16_t *: operation##_16, _Atomic uint32_t *: operation##_32, _Atomic uint64_t *: operation##_64)
#define blockmalloc_bit_try_lock(word, value) \
    BLOCKMALLOC_BIT_OPERATION(blockmalloc_bit_try_lock, word)((word), (value))
#define blockmalloc_bit_lock(word, check_owners, state) \
    BLOCKMALLOC_BIT_OPERATION(blockmalloc_bit_lock, word)((word), (check_owners), (state))
#define blockmalloc_bit_unlock(word, value) \
    atomic_store_explicit((word), (value) & ~UINT64_C(1), memory_order_release)

#endif

#endif
