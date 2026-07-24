#ifndef CBLOOM_INTERNAL_H
#define CBLOOM_INTERNAL_H

#include "cbloom.h"

#include <stddef.h>
#include <stdint.h>

#define CBLOOM_LANES 8u
#define CBLOOM_PREFETCH_DISTANCE 8u

typedef struct cbloom_block {
    uint32_t words[CBLOOM_LANES];
} cbloom_block_t;

typedef struct cbloom_ops {
    void (*add_one)(cbloom_t *filter, uint64_t hash);
    bool (*test_one)(const cbloom_t *filter, uint64_t hash);
    void (*add_batch)(
        cbloom_t *filter,
        const uint64_t *hashes,
        size_t count);
    size_t (*lookup_batch)(
        const cbloom_t *filter,
        const uint64_t *hashes,
        uint8_t *results,
        size_t count);
} cbloom_ops_t;

struct cbloom {
    cbloom_block_t *blocks;
    uint32_t block_count;
    uint32_t flags;
    uint64_t capacity;
    uint64_t insert_calls;
    double target_fpr;
    cbloom_backend_t backend;
    const cbloom_ops_t *ops;
};

extern const cbloom_ops_t cbloom_scalar_ops;
extern const cbloom_ops_t cbloom_atomic_ops;

const cbloom_ops_t *cbloom_x86_avx2_ops(void);
const cbloom_ops_t *cbloom_x86_avx512_ops(void);
bool cbloom_x86_has_avx2(void);
bool cbloom_x86_has_avx512(void);

const cbloom_ops_t *cbloom_arm_neon_ops(void);
bool cbloom_arm_has_neon(void);

#if defined(CBLOOM_TESTING)
void cbloom_test_fail_allocation_on_call(unsigned int call_number);
void cbloom_test_override_backend_support(
    cbloom_backend_t backend,
    int supported);
#endif

static inline uint32_t
cbloom_block_index(const cbloom_t *filter, uint64_t hash)
{
    uint64_t high = hash >> 32;
    return (uint32_t)((high * filter->block_count) >> 32);
}

static inline cbloom_block_t *
cbloom_block_for_hash(cbloom_t *filter, uint64_t hash)
{
    return &filter->blocks[cbloom_block_index(filter, hash)];
}

static inline const cbloom_block_t *
cbloom_const_block_for_hash(const cbloom_t *filter, uint64_t hash)
{
    return &filter->blocks[cbloom_block_index(filter, hash)];
}

static inline void
cbloom_make_masks(uint64_t hash, uint32_t masks[CBLOOM_LANES])
{
    /*
     * Odd constants derived from the fractional bits of irrational values.
     * 32-bit wraparound followed by the top five bits maps each lane to one
     * of its 32 bits. Each key sets one bit in every lane.
     */
    static const uint32_t salts[CBLOOM_LANES] = {
        UINT32_C(0x47b6137b), UINT32_C(0x44974d91),
        UINT32_C(0x8824ad5b), UINT32_C(0xa2b7289d),
        UINT32_C(0x705495c7), UINT32_C(0x2df1424b),
        UINT32_C(0x9efc4947), UINT32_C(0x5c6bfb31)
    };
    uint32_t low = (uint32_t)hash;
    size_t i;

    for (i = 0; i < CBLOOM_LANES; ++i) {
        uint32_t mixed = low * salts[i];
        masks[i] = UINT32_C(1) << (mixed >> 27);
    }
}

static inline void
cbloom_prefetch_hash(const cbloom_t *filter, uint64_t hash)
{
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(cbloom_const_block_for_hash(filter, hash), 0, 1);
#else
    (void)filter;
    (void)hash;
#endif
}

#endif
