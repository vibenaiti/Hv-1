#define _POSIX_C_SOURCE 200809L
#define HVP_USERMODE_TEST 1

#include "hv_identity_masking.h"

#include <errno.h>
#include <inttypes.h>
#include <immintrin.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TEST_ENGINE_COUNT 4u
#define TEST_STRESS_ITERS 50000u
#define TEST_BENCH_SAMPLES 20000u
#define HVP_CPUID_HV_BIT_TEST (UINT32_C(1) << 31)

static unsigned g_failures;

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        ++g_failures; \
        printf("[FAIL] %s\n", (message)); \
    } else { \
        printf("[PASS] %s\n", (message)); \
    } \
} while (0)

typedef struct _TEST_FIXTURE {
    HVP_IDENTITY_ENGINE *Engine;
    HVP_T5_TELEMETRY *Telemetry;
} TEST_FIXTURE;

static int
fixture_create(TEST_FIXTURE *fixture, UINT32 cpu)
{
    if (posix_memalign((void **)&fixture->Engine, 64u,
                       sizeof(*fixture->Engine)) != 0) {
        return -1;
    }
    if (posix_memalign((void **)&fixture->Telemetry, 64u,
                       sizeof(*fixture->Telemetry)) != 0) {
        free(fixture->Engine);
        fixture->Engine = NULL;
        return -1;
    }
    memset(fixture->Engine, 0, sizeof(*fixture->Engine));
    memset(fixture->Telemetry, 0, sizeof(*fixture->Telemetry));
    if (HvpIdentityInit(fixture->Engine, fixture->Telemetry, cpu) !=
        HVP_IDENTITY_OK) {
        free(fixture->Telemetry);
        free(fixture->Engine);
        fixture->Telemetry = NULL;
        fixture->Engine = NULL;
        return -1;
    }
    return 0;
}

static void
fixture_destroy(TEST_FIXTURE *fixture)
{
    free(fixture->Telemetry);
    free(fixture->Engine);
    fixture->Telemetry = NULL;
    fixture->Engine = NULL;
}

static UINT32
pack4(const char text[4])
{
    UINT32 value;
    memcpy(&value, text, sizeof(value));
    return value;
}

static HVP_CPUID_REGS
sample_regs(void)
{
    HVP_CPUID_REGS regs;
    regs.Eax = UINT32_C(0x11223344);
    regs.Ebx = UINT32_C(0x55667788);
    regs.Ecx = UINT32_C(0x10203040);
    regs.Edx = UINT32_C(0xAABBCCDD);
    return regs;
}

static int
publish_transparent(TEST_FIXTURE *fixture, UINT64 generation)
{
    HVP_CPUID_POLICY policies[3];
    UINT32 count = HvpIdentityBuildTransparentPolicy(policies, 3u);
    return HvpIdentityPublishConfig(fixture->Engine, policies, count,
                                    generation, 0u);
}

static void
test_init_crc_and_transparency(void)
{
    TEST_FIXTURE fixture = {0};
    HVP_CPUID_REGS original;
    HVP_CPUID_REGS regs;
    HVP_IDENTITY_STATUS status;
    UINT32 crc_a;
    UINT32 crc_b;

    CHECK(fixture_create(&fixture, 7u) == 0, "per-vCPU engine initializes");
    if (fixture.Engine == NULL) {
        return;
    }
    CHECK(hvp_atomic_load_u64(&fixture.Engine->Seq) == 2u,
          "initial publish is even and advances by two");
    CHECK(hvp_atomic_load_u32(&fixture.Engine->Mode) == HVP_MODE_EMULATE,
          "engine enters emulate only after publish");
    CHECK(HvpIdentitySnapshotValid(fixture.Engine),
          "snapshot and active LUT pass CRC validation");
    CHECK(fixture.Engine->Snapshot.MaxVendorLeaf == UINT32_C(0x40000001),
          "snapshot preserves explicit HVCore maximum leaf");

    original = sample_regs();
    regs = original;
    status = HvpIdentityCpuid(fixture.Engine, 1u, 0u, &regs);
    CHECK(status == HVP_IDENTITY_OK, "CPUID.1 returns an emulated answer");
    CHECK(regs.Eax == original.Eax && regs.Ebx == original.Ebx &&
          regs.Edx == original.Edx, "CPUID.1 preserves unrelated registers");
    CHECK((regs.Ecx & HVP_CPUID_HV_BIT_TEST) != 0u &&
          (regs.Ecx & ~HVP_CPUID_HV_BIT_TEST) ==
          (original.Ecx & ~HVP_CPUID_HV_BIT_TEST),
          "CPUID.1 preserves hypervisor-present and other ECX bits");

    regs = original;
    status = HvpIdentityCpuid(fixture.Engine, UINT32_C(0x40000000), 0u,
                              &regs);
    CHECK(status == HVP_IDENTITY_OK && regs.Eax == UINT32_C(0x40000001) &&
          regs.Ebx == pack4("HVCo") && regs.Ecx == pack4("reHV") &&
          regs.Edx == pack4("Core"),
          "HVCore vendor leaf remains explicit and visible");
    regs = original;
    status = HvpIdentityCpuid(fixture.Engine, UINT32_C(0x40000001), 0u,
                              &regs);
    CHECK(status == HVP_IDENTITY_OK && regs.Eax == HVP_SNAPSHOT_VERSION,
          "HVCore interface version leaf remains explicit");

    regs = original;
    status = HvpIdentityCpuid(fixture.Engine, UINT32_C(0x12345678), 3u,
                              &regs);
    CHECK(status == HVP_IDENTITY_OK && memcmp(&regs, &original,
                                                 sizeof(regs)) == 0,
          "unknown leaves use the native passthrough entry");

    crc_a = HvpCrc32("123456789", 9u);
    crc_b = HvpCrc32("123456788", 9u);
    CHECK(crc_a != 0u && crc_a != crc_b &&
          HvpCrc32("123456789", 9u) == crc_a,
          "CRC32 is deterministic and detects input corruption");

    fixture.Engine->Snapshot.Crc32 ^= 1u;
    original = sample_regs();
    regs = original;
    status = HvpIdentityCpuid(fixture.Engine, 1u, 0u, &regs);
    CHECK(status == HVP_IDENTITY_FAIL_CLOSED,
          "corrupt snapshot enters fail-closed status");
    CHECK(memcmp(&regs, &original, sizeof(regs)) == 0,
          "CRC failure never commits a partially validated response");
    CHECK(hvp_atomic_load_u32(&fixture.Engine->Mode) ==
          HVP_MODE_NATIVE_PASSTHROUGH,
          "CRC failure atomically selects native passthrough");
    CHECK(fixture.Engine->CrcFailCount != 0u &&
          fixture.Engine->FailCloseCount != 0u,
          "CRC and fail-close counters are recorded");

    CHECK(publish_transparent(&fixture, 2u) == HVP_IDENTITY_OK,
          "engine can republish after CRC fail-closed state");
    fixture.Engine->Lut[HVP_LUT_INDEX(1u, 0u)].OrEcx ^= 2u;
    CHECK(!HvpIdentitySnapshotValid(fixture.Engine),
          "active-LUT corruption is detected by full validation");
    CHECK(publish_transparent(&fixture, 3u) == HVP_IDENTITY_OK,
          "LUT corruption is replaced by a fresh validated publish");

    fixture_destroy(&fixture);
}

static void
test_seqlock_and_reserved_identity(void)
{
    TEST_FIXTURE fixture = {0};
    HVP_CPUID_POLICY policies[3];
    HVP_CPUID_REGS original;
    HVP_CPUID_REGS regs;
    UINT64 stable;
    UINT64 odd;

    CHECK(fixture_create(&fixture, 8u) == 0, "seqlock fixture initializes");
    if (fixture.Engine == NULL) {
        return;
    }
    stable = hvp_atomic_load_u64(&fixture.Engine->Seq);
    odd = stable + 1u;
    hvp_atomic_store_u64(&fixture.Engine->Seq, odd);
    CHECK(HvpIdentityPublishConfig(fixture.Engine, NULL, 0u, 10u, 0u) ==
          HVP_IDENTITY_WRITER_BUSY,
          "writer rejects an already odd sequence");
    CHECK(hvp_atomic_load_u64(&fixture.Engine->Seq) == odd,
          "busy writer does not modify an odd sequence");

    original = sample_regs();
    regs = original;
    CHECK(HvpIdentityCpuid(fixture.Engine, 1u, 0u, &regs) ==
          HVP_IDENTITY_NATIVE && memcmp(&regs, &original,
                                           sizeof(regs)) == 0,
          "reader rejects odd sequence without modifying native registers");

    hvp_atomic_store_u64(&fixture.Engine->Seq, stable);
    CHECK(publish_transparent(&fixture, 10u) == HVP_IDENTITY_OK,
          "writer acquires an even sequence and publishes");
    CHECK(hvp_atomic_load_u64(&fixture.Engine->Seq) == stable + 2u,
          "publish releases exactly claimed sequence plus two");

    memset(policies, 0, sizeof(policies));
    policies[0].Leaf = 1u;
    policies[0].SubLeaf = 0u;
    policies[0].AndEcx = 0u;
    policies[0].OrEcx = 0u;
    CHECK(HvpIdentityPublishConfig(fixture.Engine, policies, 1u, 11u, 0u) ==
          HVP_IDENTITY_LUT_COLLISION,
          "publish rejects an attempt to hide CPUID hypervisor-present");
    regs = original;
    CHECK(HvpIdentityCpuid(fixture.Engine, 1u, 0u, &regs) ==
          HVP_IDENTITY_OK && (regs.Ecx & HVP_CPUID_HV_BIT_TEST) != 0u,
          "reserved transparent identity survives rejected publish");
    fixture_destroy(&fixture);
}

typedef struct _RING_STRESS_CONTEXT {
    HVP_T5_TELEMETRY *Ring;
    _Atomic int Done;
    UINT32 Produced;
    UINT64 Consumed;
    UINT64 LastSequence;
    UINT32 BadEvents;
} RING_STRESS_CONTEXT;

static void *
ring_producer(void *argument)
{
    RING_STRESS_CONTEXT *context = (RING_STRESS_CONTEXT *)argument;
    UINT32 i;
    for (i = 0u; i < context->Produced; ++i) {
        HvpT5TelemetryRecord(context->Ring, HVP_T5_SNAPSHOT_INIT,
                             i, (UINT64)i, (UINT64)i);
    }
    atomic_store_explicit(&context->Done, 1, memory_order_release);
    return NULL;
}

static void *
ring_consumer(void *argument)
{
    RING_STRESS_CONTEXT *context = (RING_STRESS_CONTEXT *)argument;
    HVP_T5_EVENT batch[64];
    for (;;) {
        UINT32 n = HvpT5TelemetryDrain(context->Ring, batch, 64u);
        UINT32 i;
        for (i = 0u; i < n; ++i) {
            if (batch[i].CpuId != context->Ring->CpuIndex ||
                batch[i].Code != HVP_T5_SNAPSHOT_INIT ||
                batch[i].Sequence <= context->LastSequence) {
                ++context->BadEvents;
            }
            context->LastSequence = batch[i].Sequence;
            ++context->Consumed;
        }
        if (atomic_load_explicit(&context->Done, memory_order_acquire) != 0 &&
            hvp_atomic_load_u64(&context->Ring->Tail) >=
            hvp_atomic_load_u64(&context->Ring->Head)) {
            break;
        }
    }
    return NULL;
}

static void
test_spsc_telemetry(void)
{
    HVP_T5_TELEMETRY *ring = NULL;
    HVP_T5_EVENT *events = NULL;
    HVP_T5_EVENT one;
    RING_STRESS_CONTEXT context;
    pthread_t producer;
    pthread_t consumer;
    UINT32 i;
    UINT64 drops;

    CHECK(posix_memalign((void **)&ring, 64u, sizeof(*ring)) == 0,
          "SPSC ring allocation succeeds");
    if (ring == NULL) {
        return;
    }
    HvpT5TelemetryInit(ring, 17u);
    for (i = 0u; i < HVP_T5_RING_CAPACITY; ++i) {
        HvpT5TelemetryRecord(ring, HVP_T5_SNAPSHOT_INIT, i, i, i);
    }
    HvpT5TelemetryRecord(ring, HVP_T5_RING_OVERFLOW, 0u, 0u, 0u);
    drops = hvp_atomic_load_u64(&ring->DropCount);
    CHECK(drops == 1u && hvp_atomic_load_u64(&ring->Head) ==
          HVP_T5_RING_CAPACITY,
          "full SPSC ring drops without overwriting published events");

    events = calloc(HVP_T5_RING_CAPACITY, sizeof(*events));
    CHECK(events != NULL && HvpT5TelemetryDrain(ring, events,
                                                   HVP_T5_RING_CAPACITY) ==
          HVP_T5_RING_CAPACITY,
          "consumer drains the complete ring in order");
    if (events != NULL) {
        CHECK(events[0].Sequence == 1u &&
              events[HVP_T5_RING_CAPACITY - 1u].Sequence ==
              HVP_T5_RING_CAPACITY,
              "drain preserves SPSC sequence ownership");
    }
    HvpT5TelemetryRecord(ring, HVP_T5_SNAPSHOT_INIT, 1u, 1u, 1u);
    CHECK(HvpT5TelemetryDrain(ring, &one, 1u) == 1u &&
          one.Sequence == HVP_T5_RING_CAPACITY + 1u,
          "consumer release permits producer reuse");

    memset(&context, 0, sizeof(context));
    context.Ring = ring;
    context.Produced = TEST_STRESS_ITERS;
    atomic_init(&context.Done, 0);
    CHECK(pthread_create(&producer, NULL, ring_producer, &context) == 0 &&
          pthread_create(&consumer, NULL, ring_consumer, &context) == 0,
          "SPSC producer and consumer start independently");
    (void)pthread_join(producer, NULL);
    (void)pthread_join(consumer, NULL);
    CHECK(context.BadEvents == 0u,
          "concurrent SPSC drain observes no torn or out-of-order records");
    CHECK(context.Consumed + hvp_atomic_load_u64(&ring->DropCount) ==
          (UINT64)TEST_STRESS_ITERS + 1u,
          "SPSC ownership accounts for every attempted event");

    free(events);
    free(ring);
}

typedef struct _ENGINE_WORKER_CONTEXT {
    TEST_FIXTURE *Fixture;
    UINT32 Iterations;
    UINT32 Errors;
} ENGINE_WORKER_CONTEXT;

static void *
engine_worker(void *argument)
{
    ENGINE_WORKER_CONTEXT *context = (ENGINE_WORKER_CONTEXT *)argument;
    UINT32 i;
    for (i = 0u; i < context->Iterations; ++i) {
        HVP_CPUID_REGS regs = sample_regs();
        HVP_IDENTITY_STATUS status = HvpIdentityCpuid(
            context->Fixture->Engine, 1u, 0u, &regs);
        if (status != HVP_IDENTITY_OK ||
            (regs.Ecx & HVP_CPUID_HV_BIT_TEST) == 0u) {
            ++context->Errors;
        }
    }
    return NULL;
}

static void
test_concurrent_per_vcpu_stress(void)
{
    TEST_FIXTURE fixtures[TEST_ENGINE_COUNT] = {{0}};
    ENGINE_WORKER_CONTEXT contexts[TEST_ENGINE_COUNT];
    pthread_t threads[TEST_ENGINE_COUNT];
    HVP_IDENTITY_ENGINE *engines[TEST_ENGINE_COUNT];
    HVP_IDENTITY_TOTALS totals;
    UINT32 i;
    int create_ok = 1;

    for (i = 0u; i < TEST_ENGINE_COUNT; ++i) {
        if (fixture_create(&fixtures[i], i) != 0) {
            create_ok = 0;
        }
        contexts[i].Fixture = &fixtures[i];
        contexts[i].Iterations = TEST_STRESS_ITERS;
        contexts[i].Errors = 0u;
        engines[i] = fixtures[i].Engine;
    }
    CHECK(create_ok != 0, "independent per-vCPU engines initialize for stress");
    if (create_ok != 0) {
        for (i = 0u; i < TEST_ENGINE_COUNT; ++i) {
            (void)pthread_create(&threads[i], NULL, engine_worker,
                                 &contexts[i]);
        }
        for (i = 0u; i < TEST_ENGINE_COUNT; ++i) {
            (void)pthread_join(threads[i], NULL);
            CHECK(contexts[i].Errors == 0u,
                  "per-vCPU owner completes concurrent CPUID stress");
            CHECK(fixtures[i].Engine->EmulatedCount == TEST_STRESS_ITERS,
                  "per-vCPU counter has one producer and no global contention");
        }
        HvpIdentityAggregateTotals(engines, TEST_ENGINE_COUNT, &totals);
        CHECK(totals.Emulated == (UINT64)TEST_ENGINE_COUNT * TEST_STRESS_ITERS,
              "out-of-band aggregation sums per-vCPU counters");
    }
    for (i = 0u; i < TEST_ENGINE_COUNT; ++i) {
        fixture_destroy(&fixtures[i]);
    }
}

static inline UINT64
read_tsc(unsigned *aux)
{
    UINT64 value;
    _mm_lfence();
    value = __rdtscp(aux);
    _mm_lfence();
    return value;
}

static int
compare_u64(const void *left, const void *right)
{
    UINT64 a = *(const UINT64 *)left;
    UINT64 b = *(const UINT64 *)right;
    return (a > b) - (a < b);
}

static void
test_cycle_benchmark(void)
{
    TEST_FIXTURE fixture = {0};
    UINT64 *samples;
    UINT64 *empty;
    HVP_CPUID_REGS regs;
    UINT64 sum = 0u;
    UINT64 empty_sum = 0u;
    UINT64 p50;
    UINT64 p99;
    UINT64 minimum;
    UINT64 maximum;
    UINT64 empty_p50;
    unsigned aux_start = 0u;
    unsigned aux_end = 0u;
    UINT32 migrated = 0u;
    UINT32 i;

    CHECK(fixture_create(&fixture, 31u) == 0, "benchmark fixture initializes");
    if (fixture.Engine == NULL) {
        return;
    }
    samples = calloc(TEST_BENCH_SAMPLES, sizeof(*samples));
    empty = calloc(TEST_BENCH_SAMPLES, sizeof(*empty));
    CHECK(samples != NULL && empty != NULL, "benchmark sample buffers allocate");
    if (samples == NULL || empty == NULL) {
        free(samples);
        free(empty);
        fixture_destroy(&fixture);
        return;
    }
    regs = sample_regs();
    (void)HvpIdentityCpuid(fixture.Engine, 1u, 0u, &regs);
    for (i = 0u; i < TEST_BENCH_SAMPLES; ++i) {
        UINT64 start;
        UINT64 end;
        unsigned a;
        unsigned b;
        regs = sample_regs();
        start = read_tsc(&a);
        (void)HvpIdentityCpuid(fixture.Engine, 1u, 0u, &regs);
        end = read_tsc(&b);
        samples[i] = end - start;
        sum += samples[i];
        if (i == 0u) {
            aux_start = a;
        }
        aux_end = b;
        if (a != b) {
            ++migrated;
        }
        start = read_tsc(&a);
        _mm_lfence();
        end = read_tsc(&b);
        empty[i] = end - start;
        empty_sum += empty[i];
    }
    qsort(samples, TEST_BENCH_SAMPLES, sizeof(*samples), compare_u64);
    qsort(empty, TEST_BENCH_SAMPLES, sizeof(*empty), compare_u64);
    p50 = samples[TEST_BENCH_SAMPLES / 2u];
    p99 = samples[(TEST_BENCH_SAMPLES * 99u) / 100u];
    minimum = samples[0];
    maximum = samples[TEST_BENCH_SAMPLES - 1u];
    empty_p50 = empty[TEST_BENCH_SAMPLES / 2u];
    printf("[BENCH] method=RDTSCP+LFENCE raw bracket cycles cpu_aux=%u->%u migrated=%u samples=%u p50=%" PRIu64 " p99=%" PRIu64 " jitter_p99_minus_p50=%" PRIu64 " min=%" PRIu64 " max=%" PRIu64 " empty_p50=%" PRIu64 " raw_sum=%" PRIu64 " empty_sum=%" PRIu64 "\n",
           aux_start, aux_end, migrated, TEST_BENCH_SAMPLES, p50, p99,
           p99 - p50, minimum, maximum, empty_p50, sum, empty_sum);
    CHECK(p99 >= p50 && maximum >= p99,
          "benchmark percentiles are ordered from measured samples");
    printf("[BENCH] limitation=raw function bracket includes RDTSCP/LFENCE overhead; no <=50-cycle claim; WDK or bare-metal ABI is not measured here\n");
    free(samples);
    free(empty);
    fixture_destroy(&fixture);
}

int
main(void)
{
    printf("Sprint 5 identity reliability harness\n");
    test_init_crc_and_transparency();
    test_seqlock_and_reserved_identity();
    test_spsc_telemetry();
    test_concurrent_per_vcpu_stress();
    test_cycle_benchmark();
    printf("RESULT failures=%u\n", g_failures);
    return g_failures == 0u ? 0 : 1;
}
