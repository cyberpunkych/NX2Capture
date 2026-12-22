#include "nx2/telemetry.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_fails;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", msg);
        g_fails++;
    }
}

static void expect_near(double got, double want, double eps, const char *msg)
{
    if (fabs(got - want) > eps) {
        fprintf(stderr, "FAIL: %s (got %.6f want %.6f)\n", msg, got, want);
        g_fails++;
    }
}

static void expect_u64(uint64_t got, uint64_t want, const char *msg)
{
    if (got != want) {
        fprintf(stderr, "FAIL: %s (got %llu want %llu)\n", msg,
                (unsigned long long)got, (unsigned long long)want);
        g_fails++;
    }
}

static int failing_memory(void *user, uint64_t *out_bytes)
{
    (void)user;
    (void)out_bytes;
    return -1;
}

static int fixed_memory(void *user, uint64_t *out_bytes)
{
    *out_bytes = *(uint64_t *)user;
    return 0;
}

int main(void)
{
    uint64_t samples[100];
    uint32_t i;
    nx2_tel tel;
    nx2_tel_stats stats;
    nx2_tel_config cfg;
    uint64_t t;
    uint64_t mem = 123456789ull;

    expect_near(nx2_tel_ns_to_ms(16666667ull), 16.666667, 0.0001, "ns to ms");
    expect_near(nx2_tel_fps_from_ns(16666667ull), 60.0, 0.01, "60 fps frame");
    expect_near(nx2_tel_fps_from_ns(0), 0.0, 0.0, "zero frame fps");

    for (i = 0; i < 100; i++)
        samples[i] = (uint64_t)(100 - i) * 1000000ull; /* 100ms .. 1ms */
    nx2_tel_sort_u64(samples, 100);
    expect_u64(samples[0], 1000000ull, "sort min");
    expect_u64(samples[99], 100000000ull, "sort max");
    expect_u64(nx2_tel_percentile_sorted_ns(samples, 100, 50.0), 50000000ull, "p50");
    expect_u64(nx2_tel_percentile_sorted_ns(samples, 100, 95.0), 95000000ull, "p95");
    expect_u64(nx2_tel_percentile_sorted_ns(samples, 100, 99.0), 99000000ull, "p99");
    expect_near(nx2_tel_low_fps_sorted(samples, 100, 0.01), 10.0, 0.0001,
                "1% low is slowest 1ms-unit frame at 100ms");

    /* 1000 frames of 10ms plus one 100ms hitch. 0.1% low uses the hitch. */
    {
        static uint64_t big[1000];
        for (i = 0; i < 999; i++)
            big[i] = 10000000ull;
        big[999] = 100000000ull;
        nx2_tel_sort_u64(big, 1000);
        expect_near(nx2_tel_low_fps_sorted(big, 1000, 0.001), 10.0, 0.0001,
                    "0.1% low follows the hitch");
        expect_near(nx2_tel_low_fps_sorted(big, 1000, 0.01), 1000.0 / 19.0, 0.01,
                    "1% low averages 9 fast frames and one hitch");
    }

    expect_u64(nx2_tel_vk_timestamp_delta_ns(10, 20, 2.0f, 64), 20, "timestamp scale");
    expect_u64(nx2_tel_vk_timestamp_delta_ns(250, 5, 1.0f, 8), 11, "timestamp wrap 8-bit");
    expect_u64(nx2_tel_vk_timestamp_delta_ns(1, 2, 1.0f, 0), 0, "invalid bits");

    nx2_tel_config_defaults(&cfg);
    cfg.memory_poll_frames = UINT32_MAX;
    nx2_tel_init(&tel, &cfg);
    t = 1000000000ull;
    nx2_tel_mark_frame(&tel, t);
    for (i = 0; i < 60; i++) {
        t += 16666667ull;
        nx2_tel_cpu_prepare_begin(&tel, t - 4000000ull);
        nx2_tel_cpu_prepare_end(&tel, t - 1000000ull);
        nx2_tel_mark_frame(&tel, t);
    }
    nx2_tel_set_gpu_time_ns(&tel, 8000000ull);
    nx2_tel_snapshot(&tel, &stats);
    expect_u64(stats.frame_count, 60, "frame count");
    expect_near(stats.instant_fps, 60.0, 0.01, "instant fps");
    expect_near(stats.average_fps, 60.0, 0.01, "average fps");
    expect_near(stats.low_1pct_fps, 60.0, 0.01, "1% low stable");
    expect_near(stats.frame_time_ms, 16.666667, 0.001, "frame time");
    expect_near(stats.min_frame_time_ms, 16.666667, 0.001, "min frame");
    expect_near(stats.max_frame_time_ms, 16.666667, 0.001, "max frame");
    expect_near(stats.p50_frame_time_ms, 16.666667, 0.001, "snap p50");
    expect_near(stats.cpu_prepare_ms, 3.0, 0.0001, "cpu prepare");
    expect_true(stats.gpu_time_ms.state == NX2_TEL_AVAILABLE, "gpu available");
    expect_near(stats.gpu_time_ms.value, 8.0, 0.0001, "gpu ms");
    expect_true(stats.process_memory_bytes.state == NX2_TEL_UNAVAILABLE,
                "memory not polled yet");
    expect_true(stats.cpu_clock_hz.state == NX2_TEL_UNAVAILABLE, "cpu clock unavailable");
    expect_true(stats.gpu_clock_hz.state == NX2_TEL_UNAVAILABLE, "gpu clock unavailable");
    expect_true(stats.soc_temp_c.state == NX2_TEL_UNAVAILABLE, "soc temp unavailable");
    expect_true(stats.fan_level.state == NX2_TEL_UNAVAILABLE, "fan unavailable");
    expect_true(stats.gpu_load_pct.state == NX2_TEL_UNAVAILABLE, "gpu load unavailable");
    expect_u64(stats.slow_frames, 0, "no slow frames");
    expect_u64(stats.dropped_frames, 0, "no dropped frames");
    expect_u64(nx2_tel_history_ns(&tel, 0), 16666667ull, "history oldest");

    /* Hitch: 40ms is slow at 60 Hz with 150% threshold (25ms) but not a drop (33.3ms)?
     * 40ms >= 2x 16.666ms so it is also a drop. Use 30ms as slow-only. */
    t += 30000000ull;
    nx2_tel_mark_frame(&tel, t);
    t += 40000000ull;
    nx2_tel_mark_frame(&tel, t);
    nx2_tel_snapshot(&tel, &stats);
    expect_u64(stats.slow_frames, 2, "slow frames");
    expect_u64(stats.dropped_frames, 1, "dropped frames");
    expect_true(stats.max_frame_time_ms > 39.0, "max tracks hitch");
    expect_true(stats.low_1pct_fps < stats.average_fps, "1% low drops after hitch");

    nx2_tel_set_memory_reader(&tel, fixed_memory, &mem);
    nx2_tel_poll_memory(&tel);
    nx2_tel_snapshot(&tel, &stats);
    expect_true(stats.process_memory_bytes.state == NX2_TEL_AVAILABLE, "memory available");
    expect_u64(stats.process_memory_bytes.value, mem, "memory bytes");

    nx2_tel_set_memory_reader(&tel, failing_memory, NULL);
    nx2_tel_poll_memory(&tel);
    nx2_tel_snapshot(&tel, &stats);
    expect_true(stats.process_memory_bytes.state == NX2_TEL_UNAVAILABLE,
                "failed memory stays unavailable");
    expect_u64(stats.process_memory_bytes.value, 0, "unavailable memory value unused");

    nx2_tel_clear_gpu_time(&tel);
    nx2_tel_snapshot(&tel, &stats);
    expect_true(stats.gpu_time_ms.state == NX2_TEL_UNAVAILABLE, "gpu cleared");

    if (g_fails) {
        fprintf(stderr, "%d checks failed\n", g_fails);
        return 1;
    }
    printf("telemetry math tests passed\n");
    return 0;
}
