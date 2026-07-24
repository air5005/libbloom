#include "cbloom.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

int
main(void)
{
    cbloom_config_t config = cbloom_config_default(1000000, 0.01);
    cbloom_t *filter = NULL;
    cbloom_info_t info;
    uint64_t inserted[32];
    uint64_t queries[64];
    uint64_t result_mask;
    size_t positives;
    size_t i;

    for (i = 0; i < 32; ++i)
        inserted[i] = cbloom_hash_u64(i, 1234);
    for (i = 0; i < 64; ++i)
        queries[i] = cbloom_hash_u64(i, 1234);

    if (cbloom_create(&filter, &config) != CBLOOM_OK)
        return 1;

    cbloom_add_hash_batch(filter, inserted, 32);
    if (cbloom_lookup_hash_batch_mask64(
            filter, queries, 64, &result_mask, &positives) != CBLOOM_OK) {
        cbloom_destroy(filter);
        return 1;
    }

    cbloom_get_info(filter, &info);
    printf("backend=%s memory=%" PRIu64 " bytes positives=%zu\n",
           info.backend_name, info.memory_bytes, positives);
    printf("result-mask=0x%016" PRIx64 "\n", result_mask);
    cbloom_destroy(filter);
    return 0;
}
