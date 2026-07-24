#ifndef CBLOOM_H
#define CBLOOM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(CBLOOM_SHARED)
#  if defined(CBLOOM_BUILDING_LIBRARY)
#    define CBLOOM_API __declspec(dllexport)
#  else
#    define CBLOOM_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define CBLOOM_API __attribute__((visibility("default")))
#else
#  define CBLOOM_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CBLOOM_VERSION_MAJOR 0
#define CBLOOM_VERSION_MINOR 1
#define CBLOOM_VERSION_PATCH 0
#define CBLOOM_BLOCK_BYTES 32u
#define CBLOOM_MASK64_MAX_ITEMS 64u

typedef struct cbloom cbloom_t;

typedef enum cbloom_status {
    CBLOOM_OK = 0,
    CBLOOM_EINVAL = -1,
    CBLOOM_ENOMEM = -2,
    CBLOOM_EUNSUPPORTED = -3,
    CBLOOM_EOVERFLOW = -4
} cbloom_status_t;

typedef enum cbloom_backend {
    CBLOOM_BACKEND_AUTO = 0,
    CBLOOM_BACKEND_SCALAR,
    CBLOOM_BACKEND_AVX2,
    CBLOOM_BACKEND_AVX512,
    CBLOOM_BACKEND_NEON
} cbloom_backend_t;

enum {
    /*
     * Make insertions safe when multiple threads update the same filter.
     * AUTO selects the scalar atomic backend because SIMD stores cannot
     * provide the required per-word atomic semantics.
     */
    CBLOOM_F_ATOMIC_WRITES = 1u << 0,

    /* Prefetch future blocks in batch lookup and insertion loops. */
    CBLOOM_F_PREFETCH = 1u << 1
};

typedef struct cbloom_config {
    uint64_t capacity;
    double false_positive_rate;
    uint32_t flags;
    cbloom_backend_t backend;
} cbloom_config_t;

typedef struct cbloom_info {
    uint64_t capacity;
    uint64_t insert_calls;
    uint64_t block_count;
    uint64_t memory_bytes;
    double target_false_positive_rate;
    double estimated_false_positive_rate;
    uint32_t flags;
    cbloom_backend_t backend;
    const char *backend_name;
} cbloom_info_t;

/* Fill a configuration with recommended defaults. */
CBLOOM_API cbloom_config_t cbloom_config_default(
    uint64_t capacity,
    double false_positive_rate);

CBLOOM_API int cbloom_create(
    cbloom_t **out,
    const cbloom_config_t *config);

CBLOOM_API void cbloom_destroy(cbloom_t *filter);

/*
 * Clear the complete filter. The caller must exclude concurrent lookup and
 * insertion while clear is executing.
 */
CBLOOM_API void cbloom_clear(cbloom_t *filter);

/*
 * The hash APIs expect a well-distributed 64-bit hash. Use cbloom_hash_u64()
 * or cbloom_hash_bytes() when the input has not already been hashed.
 */
CBLOOM_API void cbloom_add_hash(cbloom_t *filter, uint64_t hash);

CBLOOM_API bool cbloom_maybe_contains_hash(
    const cbloom_t *filter,
    uint64_t hash);

CBLOOM_API void cbloom_add_hash_batch(
    cbloom_t *filter,
    const uint64_t *hashes,
    size_t count);

/*
 * Write one byte (0 or 1) per input and return the number of positive
 * results. Arbitrary batch sizes are supported.
 */
CBLOOM_API size_t cbloom_lookup_hash_batch(
    const cbloom_t *filter,
    const uint64_t *hashes,
    uint8_t *results,
    size_t count);

/*
 * Pack results into caller-provided 64-bit words. Bit i corresponds to input
 * i. result_word_count must be at least (count + 63) / 64.
 */
CBLOOM_API int cbloom_lookup_hash_batch_bits(
    const cbloom_t *filter,
    const uint64_t *hashes,
    size_t count,
    uint64_t *result_words,
    size_t result_word_count,
    size_t *positive_count);

/*
 * VPP-style small-vector convenience API. Handles up to 64 inputs and
 * returns the complete vector result in one mask.
 */
CBLOOM_API int cbloom_lookup_hash_batch_mask64(
    const cbloom_t *filter,
    const uint64_t *hashes,
    size_t count,
    uint64_t *result_mask,
    size_t *positive_count);

CBLOOM_API uint64_t cbloom_hash_u64(uint64_t value, uint64_t seed);

/* Fast, non-cryptographic byte hashing for trusted inputs. */
CBLOOM_API uint64_t cbloom_hash_bytes(
    const void *data,
    size_t length,
    uint64_t seed);

CBLOOM_API int cbloom_get_info(
    const cbloom_t *filter,
    cbloom_info_t *info);

CBLOOM_API bool cbloom_backend_is_supported(cbloom_backend_t backend);

CBLOOM_API const char *cbloom_backend_name(cbloom_backend_t backend);

#ifdef __cplusplus
}
#endif

#endif
