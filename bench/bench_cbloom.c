#define _POSIX_C_SOURCE 200809L

#include "cbloom.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double
seconds_since(const struct timespec *start, const struct timespec *end)
{
    return (double)(end->tv_sec - start->tv_sec) +
           (double)(end->tv_nsec - start->tv_nsec) / 1000000000.0;
}

static int
run_backend(
    cbloom_backend_t backend,
    size_t count,
    size_t batch_size,
    unsigned int hit_percent)
{
    cbloom_config_t config = cbloom_config_default(count, 0.01);
    cbloom_t *filter = NULL;
    cbloom_info_t info;
    uint64_t *inserted;
    uint64_t *queries;
    uint8_t *results;
    struct timespec start;
    struct timespec end;
    size_t offset;
    size_t positives = 0;
    double elapsed;

    if (!cbloom_backend_is_supported(backend))
        return 0;
    config.backend = backend;
    inserted = malloc(count * sizeof(*inserted));
    queries = malloc(count * sizeof(*queries));
    results = malloc(batch_size);
    if (inserted == NULL || queries == NULL || results == NULL)
        return 1;

    for (offset = 0; offset < count; ++offset) {
        inserted[offset] = cbloom_hash_u64(offset, 1234);
        queries[offset] = cbloom_hash_u64(
            offset + ((offset % 100u) < hit_percent ? 0 : count), 1234);
    }
    if (cbloom_create(&filter, &config) != CBLOOM_OK)
        return 1;
    cbloom_add_hash_batch(filter, inserted, count);

    clock_gettime(CLOCK_MONOTONIC, &start);
    for (offset = 0; offset < count; offset += batch_size) {
        size_t n = count - offset;
        if (n > batch_size)
            n = batch_size;
        positives += cbloom_lookup_hash_batch(
            filter, queries + offset, results, n);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    elapsed = seconds_since(&start, &end);
    cbloom_get_info(filter, &info);
    printf("%-8s batch=%-4zu %8.2f Mlookup/s %7.2f ns/item "
           "positives=%zu memory=%" PRIu64 "\n",
           info.backend_name,
           batch_size,
           (double)count / elapsed / 1000000.0,
           elapsed * 1000000000.0 / (double)count,
           positives,
           info.memory_bytes);

    cbloom_destroy(filter);
    free(results);
    free(queries);
    free(inserted);
    return 0;
}

int
main(int argc, char **argv)
{
    static const cbloom_backend_t backends[] = {
        CBLOOM_BACKEND_SCALAR,
        CBLOOM_BACKEND_AVX2,
        CBLOOM_BACKEND_AVX512,
        CBLOOM_BACKEND_NEON
    };
    static const size_t batches[] = {1, 8, 32, 64, 256, 1024};
    size_t count = 1000000;
    unsigned int hit_percent = 50;
    size_t i;
    size_t j;

    if (argc > 1)
        count = (size_t)strtoull(argv[1], NULL, 10);
    if (argc > 2)
        hit_percent = (unsigned int)strtoul(argv[2], NULL, 10);
    if (count == 0 || hit_percent > 100)
        return 1;

    for (i = 0; i < sizeof(backends) / sizeof(backends[0]); ++i) {
        for (j = 0; j < sizeof(batches) / sizeof(batches[0]); ++j) {
            if (run_backend(
                    backends[i], count, batches[j], hit_percent) != 0)
                return 1;
        }
    }
    return 0;
}
