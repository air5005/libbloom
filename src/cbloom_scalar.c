#include "cbloom_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static void
scalar_add_one(cbloom_t *filter, uint64_t hash)
{
    cbloom_block_t *block = cbloom_block_for_hash(filter, hash);
    uint32_t masks[CBLOOM_LANES];
    size_t i;

    cbloom_make_masks(hash, masks);
    for (i = 0; i < CBLOOM_LANES; ++i)
        block->words[i] |= masks[i];
}

static bool
scalar_test_one(const cbloom_t *filter, uint64_t hash)
{
    const cbloom_block_t *block = cbloom_const_block_for_hash(filter, hash);
    uint32_t masks[CBLOOM_LANES];
    size_t i;

    cbloom_make_masks(hash, masks);
    for (i = 0; i < CBLOOM_LANES; ++i) {
        if ((block->words[i] & masks[i]) == 0)
            return false;
    }
    return true;
}

static void
scalar_add_batch(
    cbloom_t *filter,
    const uint64_t *hashes,
    size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i) {
        if ((filter->flags & CBLOOM_F_PREFETCH) != 0 &&
            i + CBLOOM_PREFETCH_DISTANCE < count) {
            cbloom_prefetch_hash(
                filter, hashes[i + CBLOOM_PREFETCH_DISTANCE]);
        }
        scalar_add_one(filter, hashes[i]);
    }
}

static size_t
scalar_lookup_batch(
    const cbloom_t *filter,
    const uint64_t *hashes,
    uint8_t *results,
    size_t count)
{
    size_t positives = 0;
    size_t i;

    for (i = 0; i < count; ++i) {
        bool found;

        if ((filter->flags & CBLOOM_F_PREFETCH) != 0 &&
            i + CBLOOM_PREFETCH_DISTANCE < count) {
            cbloom_prefetch_hash(
                filter, hashes[i + CBLOOM_PREFETCH_DISTANCE]);
        }
        found = scalar_test_one(filter, hashes[i]);
        results[i] = (uint8_t)found;
        positives += (size_t)found;
    }
    return positives;
}

static void
atomic_add_one(cbloom_t *filter, uint64_t hash)
{
    cbloom_block_t *block = cbloom_block_for_hash(filter, hash);
    uint32_t masks[CBLOOM_LANES];
    size_t i;

    cbloom_make_masks(hash, masks);
    for (i = 0; i < CBLOOM_LANES; ++i) {
#if defined(__GNUC__) || defined(__clang__)
        __atomic_fetch_or(&block->words[i], masks[i], __ATOMIC_RELAXED);
#else
#error "Atomic mode requires GCC or Clang __atomic builtins"
#endif
    }
}

static bool
atomic_test_one(const cbloom_t *filter, uint64_t hash)
{
    const cbloom_block_t *block = cbloom_const_block_for_hash(filter, hash);
    uint32_t masks[CBLOOM_LANES];
    size_t i;

    cbloom_make_masks(hash, masks);
    for (i = 0; i < CBLOOM_LANES; ++i) {
        uint32_t word;
#if defined(__GNUC__) || defined(__clang__)
        word = __atomic_load_n(&block->words[i], __ATOMIC_RELAXED);
#else
#error "Atomic mode requires GCC or Clang __atomic builtins"
#endif
        if ((word & masks[i]) == 0)
            return false;
    }
    return true;
}

static void
atomic_add_batch(
    cbloom_t *filter,
    const uint64_t *hashes,
    size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i) {
        if ((filter->flags & CBLOOM_F_PREFETCH) != 0 &&
            i + CBLOOM_PREFETCH_DISTANCE < count) {
            cbloom_prefetch_hash(
                filter, hashes[i + CBLOOM_PREFETCH_DISTANCE]);
        }
        atomic_add_one(filter, hashes[i]);
    }
}

static size_t
atomic_lookup_batch(
    const cbloom_t *filter,
    const uint64_t *hashes,
    uint8_t *results,
    size_t count)
{
    size_t positives = 0;
    size_t i;

    for (i = 0; i < count; ++i) {
        bool found;

        if ((filter->flags & CBLOOM_F_PREFETCH) != 0 &&
            i + CBLOOM_PREFETCH_DISTANCE < count) {
            cbloom_prefetch_hash(
                filter, hashes[i + CBLOOM_PREFETCH_DISTANCE]);
        }
        found = atomic_test_one(filter, hashes[i]);
        results[i] = (uint8_t)found;
        positives += (size_t)found;
    }
    return positives;
}

const cbloom_ops_t cbloom_scalar_ops = {
    scalar_add_one,
    scalar_test_one,
    scalar_add_batch,
    scalar_lookup_batch
};

const cbloom_ops_t cbloom_atomic_ops = {
    atomic_add_one,
    atomic_test_one,
    atomic_add_batch,
    atomic_lookup_batch
};
