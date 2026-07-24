#include "cbloom_internal.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(cbloom_block_t) == CBLOOM_BLOCK_BYTES,
               "cbloom block size must match the public ABI constant");

#if defined(CBLOOM_TESTING)
static unsigned int allocation_call;
static unsigned int fail_allocation_call;
static int backend_support_override[] = {-1, -1, -1, -1, -1};

void
cbloom_test_fail_allocation_on_call(unsigned int call_number)
{
    allocation_call = 0;
    fail_allocation_call = call_number;
}

void
cbloom_test_override_backend_support(
    cbloom_backend_t backend,
    int supported)
{
    if (backend >= CBLOOM_BACKEND_AUTO &&
        backend <= CBLOOM_BACKEND_NEON) {
        backend_support_override[backend] = supported;
    }
}

static bool
should_fail_allocation(void)
{
    ++allocation_call;
    return allocation_call == fail_allocation_call;
}
#else
static bool
should_fail_allocation(void)
{
    return false;
}
#endif

static uint32_t
blocks_for_capacity(uint64_t capacity, double target_fpr)
{
    /*
     * Fixed k=8 sizing, plus 12.5% blocked-layout headroom. The estimate
     * reported by cbloom_get_info() uses a Poisson occupancy model.
     */
    long double p_root = powl((long double)target_fpr, 1.0L / 8.0L);
    long double bits = -8.0L * (long double)capacity / logl(1.0L - p_root);
    long double blocks = ceill((bits / (long double)CBLOOM_BLOCK_BYTES / 8.0L)
                               * 1.125L);

    if (blocks > (long double)(UINT32_MAX - 1u))
        return 0;
    {
        uint32_t result = (uint32_t)blocks;
        /* Keep the allocation size a multiple of the 64-byte alignment. */
        return result + (result & 1u);
    }
}

static double
estimate_fpr(uint64_t items, uint32_t blocks)
{
    static const unsigned int choose8[9] =
        {1, 8, 28, 56, 70, 56, 28, 8, 1};
    const long double a = 31.0L / 32.0L;
    long double lambda;
    long double sum = 0.0L;
    unsigned int j;

    if (items == 0)
        return 0.0;

    lambda = (long double)items / (long double)blocks;
    for (j = 0; j <= 8; ++j) {
        long double sign = (j & 1u) != 0 ? -1.0L : 1.0L;
        long double moment = expl(lambda * (powl(a, j) - 1.0L));
        sum += sign * (long double)choose8[j] * moment;
    }
    return (double)sum;
}

static int
select_backend(
    cbloom_t *filter,
    cbloom_backend_t requested)
{
    bool atomic = (filter->flags & CBLOOM_F_ATOMIC_WRITES) != 0;

    if (atomic) {
        if (requested != CBLOOM_BACKEND_AUTO &&
            requested != CBLOOM_BACKEND_SCALAR) {
            return CBLOOM_EUNSUPPORTED;
        }
        filter->backend = CBLOOM_BACKEND_SCALAR;
        filter->ops = &cbloom_atomic_ops;
        return CBLOOM_OK;
    }

    if (requested == CBLOOM_BACKEND_AUTO) {
        /*
         * The native block is 256 bits, so AVX2 avoids the frequency and
         * unused-lane costs that AVX-512 can incur for this access pattern.
         * AVX-512 remains available as an explicit backend for target-CPU
         * benchmarking.
         */
        if (cbloom_backend_is_supported(CBLOOM_BACKEND_AVX2))
            requested = CBLOOM_BACKEND_AVX2;
        else if (cbloom_backend_is_supported(CBLOOM_BACKEND_AVX512))
            requested = CBLOOM_BACKEND_AVX512;
        else if (cbloom_backend_is_supported(CBLOOM_BACKEND_NEON))
            requested = CBLOOM_BACKEND_NEON;
        else
            requested = CBLOOM_BACKEND_SCALAR;
    }

    if (!cbloom_backend_is_supported(requested))
        return CBLOOM_EUNSUPPORTED;

    filter->backend = requested;
    if (requested == CBLOOM_BACKEND_SCALAR) {
        filter->ops = &cbloom_scalar_ops;
    } else if (requested == CBLOOM_BACKEND_AVX2) {
        filter->ops = cbloom_x86_avx2_ops();
    } else if (requested == CBLOOM_BACKEND_AVX512) {
#if defined(CBLOOM_TESTING) && defined(CBLOOM_DISABLE_AVX512)
        filter->ops = &cbloom_scalar_ops;
#else
        filter->ops = cbloom_x86_avx512_ops();
#endif
    } else {
        /* The support check leaves NEON as the only remaining backend. */
#if defined(CBLOOM_TESTING) && !defined(__aarch64__)
        filter->ops = &cbloom_scalar_ops;
#else
        filter->ops = cbloom_arm_neon_ops();
#endif
    }
    return CBLOOM_OK;
}

cbloom_config_t
cbloom_config_default(uint64_t capacity, double false_positive_rate)
{
    cbloom_config_t config;

    config.capacity = capacity;
    config.false_positive_rate = false_positive_rate;
    config.flags = CBLOOM_F_PREFETCH;
    config.backend = CBLOOM_BACKEND_AUTO;
    return config;
}

int
cbloom_create(cbloom_t **out, const cbloom_config_t *config)
{
    cbloom_t *filter;
    uint32_t blocks;
    size_t bytes;
    int status;

    if (out == NULL || config == NULL)
        return CBLOOM_EINVAL;
    *out = NULL;
    if (config->capacity == 0 ||
        !(config->false_positive_rate > 0.0) ||
        !(config->false_positive_rate < 1.0) ||
        (config->flags & ~(CBLOOM_F_ATOMIC_WRITES |
                           CBLOOM_F_PREFETCH)) != 0) {
        return CBLOOM_EINVAL;
    }

    blocks = blocks_for_capacity(
        config->capacity, config->false_positive_rate);
    if (blocks == 0) {
        return CBLOOM_EOVERFLOW;
    }
#if SIZE_MAX < UINT64_MAX
    if ((uint64_t)blocks > SIZE_MAX / sizeof(cbloom_block_t))
        return CBLOOM_EOVERFLOW;
#endif
    bytes = (size_t)blocks * sizeof(cbloom_block_t);

    filter = should_fail_allocation() ? NULL : calloc(1, sizeof(*filter));
    if (filter == NULL)
        return CBLOOM_ENOMEM;
    filter->blocks = should_fail_allocation()
                         ? NULL
                         : aligned_alloc(64u, bytes);
    if (filter->blocks == NULL) {
        free(filter);
        return CBLOOM_ENOMEM;
    }
    memset(filter->blocks, 0, bytes);
    filter->block_count = blocks;
    filter->flags = config->flags;
    filter->capacity = config->capacity;
    filter->target_fpr = config->false_positive_rate;

    status = select_backend(filter, config->backend);
    if (status != CBLOOM_OK) {
        free(filter->blocks);
        free(filter);
        return status;
    }

    *out = filter;
    return CBLOOM_OK;
}

void
cbloom_destroy(cbloom_t *filter)
{
    if (filter == NULL)
        return;
    free(filter->blocks);
    free(filter);
}

void
cbloom_clear(cbloom_t *filter)
{
    if (filter == NULL)
        return;
    memset(filter->blocks, 0,
           (size_t)filter->block_count * sizeof(cbloom_block_t));
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(&filter->insert_calls, 0, __ATOMIC_RELAXED);
#else
    filter->insert_calls = 0;
#endif
}

void
cbloom_add_hash(cbloom_t *filter, uint64_t hash)
{
    if (filter == NULL)
        return;
    filter->ops->add_one(filter, hash);
#if defined(__GNUC__) || defined(__clang__)
    __atomic_fetch_add(&filter->insert_calls, 1, __ATOMIC_RELAXED);
#else
    ++filter->insert_calls;
#endif
}

bool
cbloom_maybe_contains_hash(const cbloom_t *filter, uint64_t hash)
{
    if (filter == NULL)
        return false;
    return filter->ops->test_one(filter, hash);
}

void
cbloom_add_hash_batch(
    cbloom_t *filter,
    const uint64_t *hashes,
    size_t count)
{
    if (filter == NULL || (hashes == NULL && count != 0))
        return;
    filter->ops->add_batch(filter, hashes, count);
#if defined(__GNUC__) || defined(__clang__)
    __atomic_fetch_add(&filter->insert_calls, count, __ATOMIC_RELAXED);
#else
    filter->insert_calls += count;
#endif
}

size_t
cbloom_lookup_hash_batch(
    const cbloom_t *filter,
    const uint64_t *hashes,
    uint8_t *results,
    size_t count)
{
    if (filter == NULL || results == NULL ||
        (hashes == NULL && count != 0)) {
        return 0;
    }
    return filter->ops->lookup_batch(filter, hashes, results, count);
}

int
cbloom_lookup_hash_batch_bits(
    const cbloom_t *filter,
    const uint64_t *hashes,
    size_t count,
    uint64_t *result_words,
    size_t result_word_count,
    size_t *positive_count)
{
    uint8_t temporary[CBLOOM_MASK64_MAX_ITEMS];
    size_t required = (count + 63u) / 64u;
    size_t positives = 0;
    size_t offset;

    if (filter == NULL || result_words == NULL ||
        (hashes == NULL && count != 0) ||
        result_word_count < required) {
        return CBLOOM_EINVAL;
    }
    memset(result_words, 0, required * sizeof(*result_words));
    for (offset = 0; offset < count; offset += 64u) {
        size_t chunk = count - offset;
        size_t i;

        if (chunk > 64u)
            chunk = 64u;
        positives += filter->ops->lookup_batch(
            filter, hashes + offset, temporary, chunk);
        for (i = 0; i < chunk; ++i) {
            if (temporary[i] != 0)
                result_words[offset / 64u] |= UINT64_C(1) << i;
        }
    }
    if (positive_count != NULL)
        *positive_count = positives;
    return CBLOOM_OK;
}

int
cbloom_lookup_hash_batch_mask64(
    const cbloom_t *filter,
    const uint64_t *hashes,
    size_t count,
    uint64_t *result_mask,
    size_t *positive_count)
{
    if (count > CBLOOM_MASK64_MAX_ITEMS || result_mask == NULL)
        return CBLOOM_EINVAL;
    return cbloom_lookup_hash_batch_bits(
        filter, hashes, count, result_mask, 1, positive_count);
}

static uint64_t
mix64(uint64_t value)
{
    value ^= value >> 30;
    value *= UINT64_C(0xbf58476d1ce4e5b9);
    value ^= value >> 27;
    value *= UINT64_C(0x94d049bb133111eb);
    value ^= value >> 31;
    return value;
}

uint64_t
cbloom_hash_u64(uint64_t value, uint64_t seed)
{
    return mix64(value + seed + UINT64_C(0x9e3779b97f4a7c15));
}

uint64_t
cbloom_hash_bytes(const void *data, size_t length, uint64_t seed)
{
    const uint8_t *bytes = data;
    uint64_t hash = seed ^ ((uint64_t)length * UINT64_C(0x9e3779b97f4a7c15));
    size_t offset = 0;

    if (data == NULL && length != 0)
        return 0;
    while (length - offset >= sizeof(uint64_t)) {
        uint64_t word;
        memcpy(&word, bytes + offset, sizeof(word));
        hash ^= mix64(word + UINT64_C(0x517cc1b727220a95));
        hash = (hash << 27 | hash >> 37) * UINT64_C(0x3c79ac492ba7b653);
        offset += sizeof(uint64_t);
    }
    if (offset < length) {
        uint64_t tail = 0;
        memcpy(&tail, bytes + offset, length - offset);
        hash ^= mix64(tail + UINT64_C(0x1c69b3f74ac4ae35));
    }
    return mix64(hash);
}

int
cbloom_get_info(const cbloom_t *filter, cbloom_info_t *info)
{
    uint64_t inserts;

    if (filter == NULL || info == NULL)
        return CBLOOM_EINVAL;
#if defined(__GNUC__) || defined(__clang__)
    inserts = __atomic_load_n(&filter->insert_calls, __ATOMIC_RELAXED);
#else
    inserts = filter->insert_calls;
#endif
    info->capacity = filter->capacity;
    info->insert_calls = inserts;
    info->block_count = filter->block_count;
    info->memory_bytes =
        (uint64_t)filter->block_count * sizeof(cbloom_block_t);
    info->target_false_positive_rate = filter->target_fpr;
    info->estimated_false_positive_rate =
        estimate_fpr(inserts, filter->block_count);
    info->flags = filter->flags;
    info->backend = filter->backend;
    info->backend_name = cbloom_backend_name(filter->backend);
    return CBLOOM_OK;
}

bool
cbloom_backend_is_supported(cbloom_backend_t backend)
{
#if defined(CBLOOM_TESTING)
    if (backend >= CBLOOM_BACKEND_AUTO &&
        backend <= CBLOOM_BACKEND_NEON &&
        backend_support_override[backend] >= 0) {
        return backend_support_override[backend] != 0;
    }
#endif
    switch (backend) {
    case CBLOOM_BACKEND_AUTO:
    case CBLOOM_BACKEND_SCALAR:
        return true;
    case CBLOOM_BACKEND_AVX2:
        return cbloom_x86_has_avx2();
    case CBLOOM_BACKEND_AVX512:
        return cbloom_x86_has_avx512();
    case CBLOOM_BACKEND_NEON:
        return cbloom_arm_has_neon();
    default:
        return false;
    }
}

const char *
cbloom_backend_name(cbloom_backend_t backend)
{
    switch (backend) {
    case CBLOOM_BACKEND_AUTO:
        return "auto";
    case CBLOOM_BACKEND_SCALAR:
        return "scalar";
    case CBLOOM_BACKEND_AVX2:
        return "avx2";
    case CBLOOM_BACKEND_AVX512:
        return "avx512";
    case CBLOOM_BACKEND_NEON:
        return "neon";
    default:
        return "unknown";
    }
}
