#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>
#include <pthread.h>

#include "cbloom.h"
#include "cbloom_internal.h"

#define TEST_CAPACITY UINT64_C(100000)
#define TEST_SEED UINT64_C(0x123456789abcdef0)

static uint64_t
test_hash(uint64_t value)
{
    return cbloom_hash_u64(value, TEST_SEED);
}

static cbloom_t *
create_filter(
    uint64_t capacity,
    double fpr,
    uint32_t flags,
    cbloom_backend_t backend)
{
    cbloom_config_t config = cbloom_config_default(capacity, fpr);
    cbloom_t *filter = NULL;

    config.flags = flags;
    config.backend = backend;
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_OK);
    _assert_ptr_not_equal_msg(filter, NULL, __FILE__, __LINE__, NULL);
    return filter;
}

static void
test_config_validation(void **state)
{
    cbloom_t *filter = (cbloom_t *)(uintptr_t)1;
    cbloom_config_t config;

    (void)state;
    assert_int_equal(cbloom_create(NULL, NULL), CBLOOM_EINVAL);

    config = cbloom_config_default(100, 0.01);
    assert_int_equal(cbloom_create(&filter, NULL), CBLOOM_EINVAL);

    config = cbloom_config_default(0, 0.01);
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EINVAL);
    assert_null(filter);

    config = cbloom_config_default(100, 0.0);
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EINVAL);

    config = cbloom_config_default(100, 1.0);
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EINVAL);

    config = cbloom_config_default(100, 0.01);
    config.flags = UINT32_MAX;
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EINVAL);

    config = cbloom_config_default(UINT64_MAX, 0.000001);
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EOVERFLOW);

    config = cbloom_config_default(100, 0.01);
    config.flags = CBLOOM_F_ATOMIC_WRITES;
    config.backend = CBLOOM_BACKEND_AVX2;
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EUNSUPPORTED);

    config.backend = CBLOOM_BACKEND_SCALAR;
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_OK);
    cbloom_destroy(filter);

    config.flags = 0;
    config.backend = (cbloom_backend_t)99;
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_EUNSUPPORTED);
}

static void
test_allocation_failures(void **state)
{
    cbloom_config_t config = cbloom_config_default(100, 0.01);
    cbloom_t *filter = NULL;

    (void)state;
    cbloom_test_fail_allocation_on_call(1);
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_ENOMEM);
    assert_null(filter);

    cbloom_test_fail_allocation_on_call(2);
    assert_int_equal(cbloom_create(&filter, &config), CBLOOM_ENOMEM);
    assert_null(filter);

    cbloom_test_fail_allocation_on_call(0);
}

static void
test_create_and_info(void **state)
{
    cbloom_t *filter;
    cbloom_info_t info;

    (void)state;
    filter = create_filter(
        TEST_CAPACITY, 0.01, CBLOOM_F_PREFETCH, CBLOOM_BACKEND_AUTO);

    assert_int_equal(cbloom_get_info(filter, &info), CBLOOM_OK);
    assert_int_equal(info.capacity, TEST_CAPACITY);
    assert_int_equal(info.insert_calls, 0);
    assert_true(info.block_count > 0);
    assert_int_equal(info.memory_bytes, info.block_count * CBLOOM_BLOCK_BYTES);
    assert_true(info.backend_name != NULL);
    assert_true(info.estimated_false_positive_rate == 0.0);

    assert_int_equal(cbloom_get_info(NULL, &info), CBLOOM_EINVAL);
    assert_int_equal(cbloom_get_info(filter, NULL), CBLOOM_EINVAL);
    cbloom_destroy(filter);
    cbloom_destroy(NULL);
}

static void
test_hash_functions(void **state)
{
    static const char text[] = "batch-oriented bloom filter";
    uint64_t a;
    uint64_t b;

    (void)state;
    a = cbloom_hash_u64(42, TEST_SEED);
    b = cbloom_hash_u64(42, TEST_SEED);
    assert_int_equal(a, b);
    assert_int_not_equal(a, cbloom_hash_u64(43, TEST_SEED));
    assert_int_not_equal(a, cbloom_hash_u64(42, TEST_SEED + 1));

    a = cbloom_hash_bytes(text, sizeof(text) - 1, TEST_SEED);
    b = cbloom_hash_bytes(text, sizeof(text) - 1, TEST_SEED);
    assert_int_equal(a, b);
    assert_int_not_equal(
        a, cbloom_hash_bytes(text, sizeof(text) - 1, TEST_SEED + 1));
    assert_int_equal(cbloom_hash_bytes(NULL, 1, TEST_SEED), 0);
    assert_int_not_equal(
        cbloom_hash_bytes(NULL, 0, TEST_SEED),
        cbloom_hash_bytes(text, 8, TEST_SEED));
}

static void
test_single_add_lookup_clear(void **state)
{
    cbloom_t *filter;
    uint64_t hashes[1024];
    uint8_t results[1024];
    size_t i;

    (void)state;
    filter = create_filter(
        1024, 0.001, CBLOOM_F_PREFETCH, CBLOOM_BACKEND_SCALAR);
    for (i = 0; i < 1024; ++i)
        hashes[i] = test_hash(i);
    cbloom_add_hash_batch(filter, hashes, 1024);
    assert_int_equal(
        cbloom_lookup_hash_batch(filter, hashes, results, 1024), 1024);
    for (i = 0; i < 1024; ++i)
        assert_true(cbloom_maybe_contains_hash(filter, hashes[i]));

    cbloom_clear(filter);
    for (i = 0; i < 1024; ++i)
        assert_false(cbloom_maybe_contains_hash(filter, hashes[i]));

    cbloom_add_hash(filter, hashes[0]);
    assert_true(cbloom_maybe_contains_hash(filter, hashes[0]));

    cbloom_destroy(filter);

    cbloom_clear(NULL);
    cbloom_add_hash(NULL, 1);
    assert_false(cbloom_maybe_contains_hash(NULL, 1));
    cbloom_add_hash_batch(NULL, hashes, 1024);
}

static void
test_batch_byte_results(void **state)
{
    cbloom_t *filter;
    uint64_t inserted[256];
    uint64_t queries[512];
    uint8_t results[512];
    size_t positives;
    size_t i;

    (void)state;
    filter = create_filter(
        256, 0.0001, CBLOOM_F_PREFETCH, CBLOOM_BACKEND_AUTO);
    for (i = 0; i < 256; ++i) {
        inserted[i] = test_hash(i);
        queries[i] = inserted[i];
        queries[256 + i] = test_hash(UINT64_C(1000000) + i);
    }

    cbloom_add_hash_batch(filter, inserted, 256);
    memset(results, 0xff, sizeof(results));
    positives = cbloom_lookup_hash_batch(filter, queries, results, 512);
    assert_true(positives >= 256);
    for (i = 0; i < 256; ++i)
        assert_int_equal(results[i], 1);
    for (i = 0; i < 512; ++i)
        assert_true(results[i] <= 1);

    assert_int_equal(cbloom_lookup_hash_batch(filter, NULL, results, 0), 0);
    assert_int_equal(cbloom_lookup_hash_batch(NULL, queries, results, 1), 0);
    assert_int_equal(cbloom_lookup_hash_batch(filter, queries, NULL, 1), 0);
    assert_int_equal(cbloom_lookup_hash_batch(filter, NULL, results, 1), 0);
    cbloom_add_hash_batch(filter, NULL, 1);
    cbloom_add_hash_batch(filter, NULL, 0);
    cbloom_destroy(filter);
}

static void
test_batch_packed_results(void **state)
{
    cbloom_t *filter;
    uint64_t inserted[130];
    uint64_t queries[130];
    uint64_t result_words[3];
    uint64_t mask;
    size_t positives = 0;
    size_t i;

    (void)state;
    filter = create_filter(130, 0.000001, 0, CBLOOM_BACKEND_AUTO);
    for (i = 0; i < 130; ++i) {
        inserted[i] = test_hash(i * 2);
        queries[i] = i < 65 ? inserted[i] : test_hash(i * 2 + 1);
    }
    cbloom_add_hash_batch(filter, inserted, 130);

    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            filter, queries, 130, result_words, 3, &positives),
        CBLOOM_OK);
    assert_true(positives >= 65);
    assert_int_equal(result_words[0], UINT64_MAX);
    assert_true((result_words[1] & UINT64_C(1)) != 0);

    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            filter, queries, 130, result_words, 2, &positives),
        CBLOOM_EINVAL);
    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            NULL, queries, 1, result_words, 3, &positives),
        CBLOOM_EINVAL);
    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            filter, NULL, 1, result_words, 3, &positives),
        CBLOOM_EINVAL);
    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            filter, queries, 1, NULL, 3, &positives),
        CBLOOM_EINVAL);

    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            filter, queries, 1, result_words, 3, NULL),
        CBLOOM_OK);
    assert_int_equal(
        cbloom_lookup_hash_batch_bits(
            filter, NULL, 0, result_words, 0, NULL),
        CBLOOM_OK);

    assert_int_equal(
        cbloom_lookup_hash_batch_mask64(
            filter, queries, 64, &mask, &positives),
        CBLOOM_OK);
    assert_int_equal(mask, UINT64_MAX);
    assert_int_equal(positives, 64);

    assert_int_equal(
        cbloom_lookup_hash_batch_mask64(
            filter, queries, 65, &mask, &positives),
        CBLOOM_EINVAL);
    assert_int_equal(
        cbloom_lookup_hash_batch_mask64(
            filter, queries, 1, NULL, &positives),
        CBLOOM_EINVAL);
    cbloom_destroy(filter);
}

static void
test_backend_consistency(void **state)
{
    static const cbloom_backend_t candidates[] = {
        CBLOOM_BACKEND_AVX2,
        CBLOOM_BACKEND_AVX512,
        CBLOOM_BACKEND_NEON
    };
    cbloom_t *scalar;
    uint64_t inserted[1000];
    uint64_t queries[2000];
    uint8_t expected[2000];
    uint8_t actual[2000];
    size_t i;
    size_t backend_index;

    (void)state;
    scalar = create_filter(1000, 0.01, 0, CBLOOM_BACKEND_SCALAR);
    for (i = 0; i < 1000; ++i) {
        inserted[i] = test_hash(i);
        queries[i] = inserted[i];
        queries[1000 + i] = test_hash(UINT64_C(10000000) + i);
    }
    cbloom_add_hash_batch(scalar, inserted, 1000);
    cbloom_lookup_hash_batch(scalar, queries, expected, 2000);

    for (backend_index = 0;
         backend_index < sizeof(candidates) / sizeof(candidates[0]);
         ++backend_index) {
        cbloom_t *candidate;

        if (!cbloom_backend_is_supported(candidates[backend_index]))
            continue;
        candidate = create_filter(1000, 0.01, 0, candidates[backend_index]);
        cbloom_add_hash_batch(candidate, inserted, 1000);
        cbloom_lookup_hash_batch(candidate, queries, actual, 2000);
        assert_memory_equal(actual, expected, sizeof(actual));
        cbloom_destroy(candidate);
    }
    cbloom_destroy(scalar);

    assert_true(cbloom_backend_is_supported(CBLOOM_BACKEND_AUTO));
    assert_true(cbloom_backend_is_supported(CBLOOM_BACKEND_SCALAR));
    assert_false(cbloom_backend_is_supported((cbloom_backend_t)99));
    assert_string_equal(
        cbloom_backend_name(CBLOOM_BACKEND_AUTO), "auto");
    assert_string_equal(
        cbloom_backend_name(CBLOOM_BACKEND_SCALAR), "scalar");
    assert_string_equal(
        cbloom_backend_name(CBLOOM_BACKEND_AVX2), "avx2");
    assert_string_equal(
        cbloom_backend_name(CBLOOM_BACKEND_AVX512), "avx512");
    assert_string_equal(
        cbloom_backend_name(CBLOOM_BACKEND_NEON), "neon");
    assert_string_equal(cbloom_backend_name((cbloom_backend_t)99), "unknown");

    /*
     * Exercise runtime-dispatch decisions that cannot execute natively on
     * every CI host. Test-only support injection maps unavailable SIMD ops to
     * scalar; hardware instruction implementations remain unexecuted.
     */
    cbloom_test_override_backend_support(CBLOOM_BACKEND_AVX512, 1);
    cbloom_test_override_backend_support(CBLOOM_BACKEND_AVX2, 0);
    cbloom_test_override_backend_support(CBLOOM_BACKEND_NEON, 0);
    scalar = create_filter(16, 0.01, 0, CBLOOM_BACKEND_AUTO);
    {
        cbloom_info_t info;
        assert_int_equal(cbloom_get_info(scalar, &info), CBLOOM_OK);
        assert_int_equal(info.backend, CBLOOM_BACKEND_AVX512);
    }
    cbloom_destroy(scalar);

    cbloom_test_override_backend_support(CBLOOM_BACKEND_AVX512, 0);
    cbloom_test_override_backend_support(CBLOOM_BACKEND_NEON, 1);
    scalar = create_filter(16, 0.01, 0, CBLOOM_BACKEND_AUTO);
    {
        cbloom_info_t info;
        assert_int_equal(cbloom_get_info(scalar, &info), CBLOOM_OK);
        assert_int_equal(info.backend, CBLOOM_BACKEND_NEON);
    }
    cbloom_destroy(scalar);

    cbloom_test_override_backend_support(CBLOOM_BACKEND_NEON, 0);
    scalar = create_filter(16, 0.01, 0, CBLOOM_BACKEND_AUTO);
    {
        cbloom_info_t info;
        assert_int_equal(cbloom_get_info(scalar, &info), CBLOOM_OK);
        assert_int_equal(info.backend, CBLOOM_BACKEND_SCALAR);
    }
    cbloom_destroy(scalar);

    cbloom_test_override_backend_support(CBLOOM_BACKEND_AVX512, -1);
    cbloom_test_override_backend_support(CBLOOM_BACKEND_AVX2, -1);
    cbloom_test_override_backend_support(CBLOOM_BACKEND_NEON, -1);
    cbloom_test_override_backend_support((cbloom_backend_t)-1, 1);
    cbloom_test_override_backend_support((cbloom_backend_t)99, 1);

#if defined(CBLOOM_DISABLE_AVX512)
    assert_false(cbloom_x86_has_avx512());
    assert_null(cbloom_x86_avx512_ops());
#endif
#if !defined(__aarch64__)
    assert_false(cbloom_arm_has_neon());
    assert_null(cbloom_arm_neon_ops());
#endif
}

static void
test_false_positive_rate(void **state)
{
    const size_t capacity = 100000;
    const size_t query_count = 300000;
    cbloom_t *filter;
    uint64_t *hashes;
    uint8_t *results;
    size_t false_positives;
    size_t offset;
    double observed;

    (void)state;
    filter = create_filter(
        capacity, 0.01, CBLOOM_F_PREFETCH, CBLOOM_BACKEND_AUTO);
    hashes = malloc(capacity * sizeof(*hashes));
    results = malloc(4096);
    _assert_ptr_not_equal_msg(hashes, NULL, __FILE__, __LINE__, NULL);
    _assert_ptr_not_equal_msg(results, NULL, __FILE__, __LINE__, NULL);

    for (offset = 0; offset < capacity; ++offset)
        hashes[offset] = test_hash(offset);
    cbloom_add_hash_batch(filter, hashes, capacity);

    false_positives = 0;
    for (offset = 0; offset < query_count; offset += 4096) {
        size_t count = query_count - offset;
        size_t i;

        if (count > 4096)
            count = 4096;
        for (i = 0; i < count; ++i) {
            hashes[i] = test_hash(
                UINT64_C(1000000000) + (uint64_t)offset + i);
        }
        false_positives += cbloom_lookup_hash_batch(
            filter, hashes, results, count);
    }
    observed = (double)false_positives / (double)query_count;
    assert_true(observed < 0.0125);

    free(results);
    free(hashes);
    cbloom_destroy(filter);
}

typedef struct writer_context {
    cbloom_t *filter;
    uint64_t first;
    size_t count;
} writer_context_t;

static void *
atomic_writer(void *argument)
{
    writer_context_t *context = argument;
    uint64_t hashes[128];
    size_t offset;

    for (offset = 0; offset < context->count; offset += 128) {
        size_t count = context->count - offset;
        size_t i;

        if (count > 128)
            count = 128;
        for (i = 0; i < count; ++i)
            hashes[i] = test_hash(context->first + offset + i);
        cbloom_add_hash_batch(context->filter, hashes, count);
    }
    return NULL;
}

static void
test_atomic_multiwriter(void **state)
{
    enum { WRITERS = 4, ITEMS_PER_WRITER = 5000 };
    cbloom_t *filter;
    pthread_t threads[WRITERS];
    writer_context_t contexts[WRITERS];
    cbloom_info_t info;
    uint64_t lookup_hashes[16];
    uint8_t lookup_results[16];
    size_t writer;

    (void)state;
    filter = create_filter(
        WRITERS * ITEMS_PER_WRITER,
        0.001,
        CBLOOM_F_ATOMIC_WRITES | CBLOOM_F_PREFETCH,
        CBLOOM_BACKEND_AUTO);

    for (writer = 0; writer < WRITERS; ++writer) {
        contexts[writer].filter = filter;
        contexts[writer].first = writer * ITEMS_PER_WRITER;
        contexts[writer].count = ITEMS_PER_WRITER;
        assert_int_equal(
            pthread_create(
                &threads[writer], NULL, atomic_writer, &contexts[writer]),
            0);
    }
    for (writer = 0; writer < WRITERS; ++writer)
        assert_int_equal(pthread_join(threads[writer], NULL), 0);

    for (writer = 0; writer < WRITERS * ITEMS_PER_WRITER; ++writer)
        assert_true(cbloom_maybe_contains_hash(filter, test_hash(writer)));

    assert_int_equal(cbloom_get_info(filter, &info), CBLOOM_OK);
    assert_int_equal(info.insert_calls, WRITERS * ITEMS_PER_WRITER);
    assert_int_equal(info.backend, CBLOOM_BACKEND_SCALAR);

    for (writer = 0; writer < 16; ++writer)
        lookup_hashes[writer] = test_hash(writer);
    assert_int_equal(
        cbloom_lookup_hash_batch(
            filter, lookup_hashes, lookup_results, 16),
        16);
    for (writer = 0; writer < 16; ++writer)
        lookup_hashes[writer] = test_hash(UINT64_C(900000000) + writer);
    assert_int_equal(
        cbloom_lookup_hash_batch(
            filter, lookup_hashes, lookup_results, 16),
        0);
    cbloom_destroy(filter);

    filter = create_filter(
        32,
        0.001,
        CBLOOM_F_ATOMIC_WRITES,
        CBLOOM_BACKEND_SCALAR);
    for (writer = 0; writer < 16; ++writer)
        lookup_hashes[writer] = test_hash(writer);
    cbloom_add_hash_batch(filter, lookup_hashes, 16);
    assert_int_equal(
        cbloom_lookup_hash_batch(
            filter, lookup_hashes, lookup_results, 16),
        16);
    cbloom_destroy(filter);
}

int
main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_config_validation),
        cmocka_unit_test(test_allocation_failures),
        cmocka_unit_test(test_create_and_info),
        cmocka_unit_test(test_hash_functions),
        cmocka_unit_test(test_single_add_lookup_clear),
        cmocka_unit_test(test_batch_byte_results),
        cmocka_unit_test(test_batch_packed_results),
        cmocka_unit_test(test_backend_consistency),
        cmocka_unit_test(test_false_positive_rate),
        cmocka_unit_test(test_atomic_multiwriter),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
