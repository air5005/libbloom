# cbloom

`cbloom` is a dependency-free C11 Bloom filter library for batch-oriented
packet and data processing. It uses one 256-bit, cache-line-resident block per
lookup and selects an optimized implementation at runtime.

Supported backends:

- portable scalar C;
- x86-64 AVX2;
- x86-64 AVX-512F + AVX-512DQ (explicit opt-in);
- AArch64 NEON;
- scalar atomic mode for concurrent writers.

The library does not depend on VPP. Its batch and 64-bit result-mask APIs are
designed to fit vector/frame processing loops such as VPP nodes.

The implementation rationale and data-plane integration pattern are documented
in [`docs/architecture.zh-CN.md`](docs/architecture.zh-CN.md).

## Build

cmocka 2.0.2 is vendored in `subprojects/cmocka` and is compiled as a Meson
subproject. The installed `libcbloom` has no cmocka dependency.

```sh
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
```

Build outputs include:

- `libcbloom.so` and `libcbloom.a`;
- `cbloom_tests`;
- `cbloom_batch_example`;
- `cbloom_bench`.

## Docker build container

Build the default release compiler image. Image creation compiles the library,
runs its unit tests, and stages installable files under
`/opt/cbloom/usr/local`:

```sh
docker build --target build -t cbloom-builder .
docker run --rm -it cbloom-builder
```

Override the Meson build type when needed:

```sh
docker build \
  --target build \
  --build-arg BUILD_TYPE=debugoptimized \
  -t cbloom-builder:debug .
```

The separate coverage target runs the strict 100% line, function, and branch
gate while the image is being built:

```sh
docker build --target coverage -t cbloom-coverage .
```

## Coverage

Coverage should use a separate build directory:

```sh
meson setup build-coverage \
  -Dbuildtype=debug \
  -Db_coverage=true \
  -Dbenchmarks=false
meson test -C build-coverage --print-errorlogs
meson compile -C build-coverage coverage-strict
```

This target requires `gcovr`. It generates
`build-coverage/cbloom-coverage.html` and fails if line, function, or branch
coverage is below 100%.

## Batch usage

```c
cbloom_config_t config = cbloom_config_default(1000000, 0.01);
cbloom_t *filter = NULL;
uint64_t hashes[64];
uint64_t result_mask;
size_t positives;

cbloom_create(&filter, &config);
cbloom_add_hash_batch(filter, hashes, 64);
cbloom_lookup_hash_batch_mask64(
    filter, hashes, 64, &result_mask, &positives);
cbloom_destroy(filter);
```

For arbitrary batch sizes:

```c
size_t positives = cbloom_lookup_hash_batch(
    filter, hashes, results, count);
```

`cbloom_lookup_hash_batch_bits()` returns packed result words, and is more
memory-efficient for large batches.

## Hash contract

The hot-path APIs consume well-distributed 64-bit hashes. Sequential IDs,
addresses and raw protocol fields must be hashed first:

```c
uint64_t hash = cbloom_hash_u64(flow_id, seed);
```

`cbloom_hash_bytes()` is provided for trusted byte strings. It is
non-cryptographic and must not be used when an attacker can deliberately
choose keys to cause collisions.

## Thread safety

Default mode supports:

- one writer with external synchronization;
- any number of concurrent readers when no writer is active.

Set `CBLOOM_F_ATOMIC_WRITES` for concurrent insertions and lookups. Atomic
mode uses the scalar backend because vector stores are not atomic. For the
fastest data-plane path, build a filter off-path and publish it as an
immutable object.

`cbloom_clear()` and `cbloom_destroy()` always require exclusive access.

## Capacity

The filter uses eight bit probes inside one cache line. Memory sizing includes
blocked-layout headroom. `cbloom_info_t::insert_calls` counts calls, not unique
keys, so duplicate insertions make the estimated false-positive rate
conservative.

Insertion beyond configured capacity remains valid, but increases the false
positive rate.

## Benchmark

```sh
./build/cbloom_bench 10000000 50
```

The first argument is the lookup count and the second is the expected hit
percentage.
Results are machine-specific. Compare backends on the deployment CPU:
AVX-512 can lose to AVX2 on CPUs that reduce clock frequency for wide-vector
instructions. `AUTO` therefore prefers AVX2 for the native 256-bit block;
AVX-512 remains selectable explicitly for target-machine measurement.
