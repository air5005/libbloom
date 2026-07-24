#include "cbloom_internal.h"

#if defined(__x86_64__) || defined(__i386__)

#include <immintrin.h>

#if defined(__GNUC__) || defined(__clang__)
#define CBLOOM_TARGET_AVX2 __attribute__((target("avx2")))
#define CBLOOM_TARGET_AVX512 \
    __attribute__((target("avx512f,avx512dq")))
#else
#define CBLOOM_TARGET_AVX2
#define CBLOOM_TARGET_AVX512
#endif

CBLOOM_TARGET_AVX2
static __m256i
avx2_masks(uint64_t hash)
{
    const __m256i salts = _mm256_set_epi32(
        (int)UINT32_C(0x5c6bfb31), (int)UINT32_C(0x9efc4947),
        (int)UINT32_C(0x2df1424b), (int)UINT32_C(0x705495c7),
        (int)UINT32_C(0xa2b7289d), (int)UINT32_C(0x8824ad5b),
        (int)UINT32_C(0x44974d91), (int)UINT32_C(0x47b6137b));
    __m256i keys = _mm256_set1_epi32((int)(uint32_t)hash);
    __m256i products = _mm256_mullo_epi32(keys, salts);
    __m256i positions = _mm256_srli_epi32(products, 27);
    return _mm256_sllv_epi32(_mm256_set1_epi32(1), positions);
}

CBLOOM_TARGET_AVX2
static void
avx2_add_one(cbloom_t *filter, uint64_t hash)
{
    cbloom_block_t *block = cbloom_block_for_hash(filter, hash);
    __m256i value = _mm256_load_si256((const __m256i *)block->words);
    __m256i mask = avx2_masks(hash);

    _mm256_store_si256(
        (__m256i *)block->words, _mm256_or_si256(value, mask));
}

CBLOOM_TARGET_AVX2
static bool
avx2_test_one(const cbloom_t *filter, uint64_t hash)
{
    const cbloom_block_t *block = cbloom_const_block_for_hash(filter, hash);
    __m256i value = _mm256_load_si256((const __m256i *)block->words);
    __m256i mask = avx2_masks(hash);

    return _mm256_testc_si256(value, mask) != 0;
}

CBLOOM_TARGET_AVX2
static void
avx2_add_batch(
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
        avx2_add_one(filter, hashes[i]);
    }
}

CBLOOM_TARGET_AVX2
static size_t
avx2_lookup_batch(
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
        found = avx2_test_one(filter, hashes[i]);
        results[i] = (uint8_t)found;
        positives += (size_t)found;
    }
    return positives;
}

static const cbloom_ops_t avx2_ops = {
    avx2_add_one,
    avx2_test_one,
    avx2_add_batch,
    avx2_lookup_batch
};

#if !defined(CBLOOM_DISABLE_AVX512)

CBLOOM_TARGET_AVX512
static __m512i
avx512_masks(uint64_t hash)
{
    const __m512i salts = _mm512_set_epi32(
        0, 0, 0, 0, 0, 0, 0, 0,
        (int)UINT32_C(0x5c6bfb31), (int)UINT32_C(0x9efc4947),
        (int)UINT32_C(0x2df1424b), (int)UINT32_C(0x705495c7),
        (int)UINT32_C(0xa2b7289d), (int)UINT32_C(0x8824ad5b),
        (int)UINT32_C(0x44974d91), (int)UINT32_C(0x47b6137b));
    __m512i keys = _mm512_set1_epi32((int)(uint32_t)hash);
    __m512i products = _mm512_mullo_epi32(keys, salts);
    __m512i positions = _mm512_srli_epi32(products, 27);
    return _mm512_sllv_epi32(_mm512_set1_epi32(1), positions);
}

CBLOOM_TARGET_AVX512
static void
avx512_add_one(cbloom_t *filter, uint64_t hash)
{
    cbloom_block_t *block = cbloom_block_for_hash(filter, hash);
    const __mmask16 active_lanes = (__mmask16)0x00ffu;
    __m512i value =
        _mm512_maskz_loadu_epi32(active_lanes, block->words);
    __m512i mask = avx512_masks(hash);

    _mm512_mask_storeu_epi32(
        block->words, active_lanes, _mm512_or_si512(value, mask));
}

CBLOOM_TARGET_AVX512
static bool
avx512_test_one(const cbloom_t *filter, uint64_t hash)
{
    const cbloom_block_t *block = cbloom_const_block_for_hash(filter, hash);
    const __mmask16 active_lanes = (__mmask16)0x00ffu;
    __m512i value =
        _mm512_maskz_loadu_epi32(active_lanes, block->words);
    __m512i mask = avx512_masks(hash);
    __mmask16 equal = _mm512_cmpeq_epi32_mask(
        _mm512_and_si512(value, mask), mask);

    return (equal & active_lanes) == active_lanes;
}

CBLOOM_TARGET_AVX512
static void
avx512_add_batch(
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
        avx512_add_one(filter, hashes[i]);
    }
}

CBLOOM_TARGET_AVX512
static size_t
avx512_lookup_batch(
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
        found = avx512_test_one(filter, hashes[i]);
        results[i] = (uint8_t)found;
        positives += (size_t)found;
    }
    return positives;
}

static const cbloom_ops_t avx512_ops = {
    avx512_add_one,
    avx512_test_one,
    avx512_add_batch,
    avx512_lookup_batch
};

#endif

bool
cbloom_x86_has_avx2(void)
{
#if defined(__GNUC__) || defined(__clang__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2");
#else
    return false;
#endif
}

bool
cbloom_x86_has_avx512(void)
{
#if defined(CBLOOM_DISABLE_AVX512)
    return false;
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx512f") &&
           __builtin_cpu_supports("avx512dq");
#else
    return false;
#endif
}

const cbloom_ops_t *
cbloom_x86_avx2_ops(void)
{
    return &avx2_ops;
}

const cbloom_ops_t *
cbloom_x86_avx512_ops(void)
{
#if defined(CBLOOM_DISABLE_AVX512)
    return NULL;
#else
    return &avx512_ops;
#endif
}

#else

bool cbloom_x86_has_avx2(void) { return false; }
bool cbloom_x86_has_avx512(void) { return false; }
const cbloom_ops_t *cbloom_x86_avx2_ops(void) { return NULL; }
const cbloom_ops_t *cbloom_x86_avx512_ops(void) { return NULL; }

#endif
