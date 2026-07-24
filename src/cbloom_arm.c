#include "cbloom_internal.h"

#if defined(__aarch64__)

#include <arm_neon.h>

static void
neon_add_one(cbloom_t *filter, uint64_t hash)
{
    cbloom_block_t *block = cbloom_block_for_hash(filter, hash);
    uint32_t masks[CBLOOM_LANES];
    size_t i;

    cbloom_make_masks(hash, masks);
    for (i = 0; i < CBLOOM_LANES; i += 4) {
        uint32x4_t value = vld1q_u32(&block->words[i]);
        uint32x4_t mask = vld1q_u32(&masks[i]);
        vst1q_u32(&block->words[i], vorrq_u32(value, mask));
    }
}

static bool
neon_test_one(const cbloom_t *filter, uint64_t hash)
{
    const cbloom_block_t *block = cbloom_const_block_for_hash(filter, hash);
    uint32_t masks[CBLOOM_LANES];
    size_t i;

    cbloom_make_masks(hash, masks);
    for (i = 0; i < CBLOOM_LANES; i += 4) {
        uint32x4_t value = vld1q_u32(&block->words[i]);
        uint32x4_t mask = vld1q_u32(&masks[i]);
        uint32x4_t equal = vceqq_u32(vandq_u32(value, mask), mask);
        if (vminvq_u32(equal) != UINT32_MAX) {
            return false;
        }
    }
    return true;
}

static void
neon_add_batch(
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
        neon_add_one(filter, hashes[i]);
    }
}

static size_t
neon_lookup_batch(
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
        found = neon_test_one(filter, hashes[i]);
        results[i] = (uint8_t)found;
        positives += (size_t)found;
    }
    return positives;
}

static const cbloom_ops_t neon_ops = {
    neon_add_one,
    neon_test_one,
    neon_add_batch,
    neon_lookup_batch
};

bool
cbloom_arm_has_neon(void)
{
    /* Advanced SIMD is mandatory in the AArch64 execution state. */
    return true;
}

const cbloom_ops_t *
cbloom_arm_neon_ops(void)
{
    return &neon_ops;
}

#else

bool cbloom_arm_has_neon(void) { return false; }
const cbloom_ops_t *cbloom_arm_neon_ops(void) { return NULL; }

#endif
