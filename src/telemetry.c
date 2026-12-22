#include "nx2/telemetry.h"

#include <string.h>
#include <time.h>

#if defined(__linux__)
#include <stdio.h>
#include <unistd.h>
#endif

#if defined(__SWITCH__)
#include <switch.h>
#endif

static nx2_tel_opt_f64 unavailable_f64(void)
{
    nx2_tel_opt_f64 m;
    m.state = NX2_TEL_UNAVAILABLE;
    m.value = 0.0;
    return m;
}

static nx2_tel_opt_u64 unavailable_u64(void)
{
    nx2_tel_opt_u64 m;
    m.state = NX2_TEL_UNAVAILABLE;
    m.value = 0;
    return m;
}

void nx2_tel_config_defaults(nx2_tel_config *cfg)
{
    if (!cfg)
        return;
    cfg->history_capacity = NX2_TEL_HISTORY_DEFAULT;
    cfg->target_fps = 60;
    cfg->slow_frame_percent = 150;
    cfg->memory_poll_frames = NX2_TEL_MEMORY_POLL_FRAMES_DEFAULT;
}

static uint64_t target_frame_ns(uint32_t target_fps)
{
    if (target_fps == 0)
        target_fps = 60;
    return 1000000000ull / (uint64_t)target_fps;
}

void nx2_tel_init(nx2_tel *tel, const nx2_tel_config *cfg)
{
    nx2_tel_config local;
    uint64_t frame_ns;

    if (!tel)
        return;

    memset(tel, 0, sizeof(*tel));
    if (cfg)
        local = *cfg;
    else
        nx2_tel_config_defaults(&local);

    if (local.history_capacity == 0)
        local.history_capacity = NX2_TEL_HISTORY_DEFAULT;
    if (local.history_capacity > NX2_TEL_HISTORY_MAX)
        local.history_capacity = NX2_TEL_HISTORY_MAX;
    if (local.target_fps == 0)
        local.target_fps = 60;
    if (local.slow_frame_percent == 0)
        local.slow_frame_percent = 150;
    if (local.memory_poll_frames == 0)
        local.memory_poll_frames = NX2_TEL_MEMORY_POLL_FRAMES_DEFAULT;

    tel->cfg = local;
    tel->history_cap = local.history_capacity;
    tel->gpu_time_ms = unavailable_f64();
    tel->process_memory_bytes = unavailable_u64();

    frame_ns = target_frame_ns(local.target_fps);
    tel->slow_threshold_ns = (frame_ns * (uint64_t)local.slow_frame_percent) / 100ull;
    tel->drop_threshold_ns = frame_ns * 2ull;
}

void nx2_tel_reset(nx2_tel *tel)
{
    nx2_tel_config cfg;
    nx2_tel_memory_fn fn;
    void *user;

    if (!tel)
        return;
    cfg = tel->cfg;
    fn = tel->memory_fn;
    user = tel->memory_user;
    nx2_tel_init(tel, &cfg);
    tel->memory_fn = fn;
    tel->memory_user = user;
}

void nx2_tel_set_memory_reader(nx2_tel *tel, nx2_tel_memory_fn fn, void *user)
{
    if (!tel)
        return;
    tel->memory_fn = fn;
    tel->memory_user = user;
}

uint64_t nx2_tel_now_ns(void)
{
#if defined(__SWITCH__)
    return armTicksToNs(armGetSystemTick());
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static uint64_t resolve_now(uint64_t now_ns)
{
    if (now_ns != 0)
        return now_ns;
    return nx2_tel_now_ns();
}

static void history_push(nx2_tel *tel, uint64_t frame_ns)
{
    if (tel->history_count == tel->history_cap) {
        tel->history_sum_ns -= tel->history_ns[tel->history_head];
    } else {
        tel->history_count++;
    }
    tel->history_ns[tel->history_head] = frame_ns;
    tel->history_sum_ns += frame_ns;
    tel->history_head++;
    if (tel->history_head >= tel->history_cap)
        tel->history_head = 0;
}

void nx2_tel_mark_frame(nx2_tel *tel, uint64_t now_ns)
{
    uint64_t now;
    uint64_t dt;

    if (!tel)
        return;

    now = resolve_now(now_ns);
    if (now == 0)
        return;

    if (!tel->have_mark) {
        tel->last_mark_ns = now;
        tel->have_mark = 1;
        return;
    }

    if (now < tel->last_mark_ns)
        dt = 0;
    else
        dt = now - tel->last_mark_ns;
    tel->last_mark_ns = now;
    tel->last_frame_ns = dt;
    tel->frame_count++;
    history_push(tel, dt);

    if (dt > tel->slow_threshold_ns)
        tel->slow_frames++;
    if (dt >= tel->drop_threshold_ns)
        tel->dropped_frames++;

    if (tel->cfg.memory_poll_frames != UINT32_MAX) {
        tel->frames_since_memory_poll++;
        if (tel->frames_since_memory_poll >= tel->cfg.memory_poll_frames) {
            tel->frames_since_memory_poll = 0;
            nx2_tel_poll_memory(tel);
        }
    }
}

void nx2_tel_cpu_prepare_begin(nx2_tel *tel, uint64_t now_ns)
{
    if (!tel)
        return;
    tel->cpu_prepare_begin_ns = resolve_now(now_ns);
    tel->cpu_prepare_open = 1;
}

void nx2_tel_cpu_prepare_end(nx2_tel *tel, uint64_t now_ns)
{
    uint64_t now;
    if (!tel || !tel->cpu_prepare_open)
        return;
    now = resolve_now(now_ns);
    if (now >= tel->cpu_prepare_begin_ns)
        tel->last_cpu_prepare_ns = now - tel->cpu_prepare_begin_ns;
    else
        tel->last_cpu_prepare_ns = 0;
    tel->cpu_prepare_open = 0;
}

void nx2_tel_set_gpu_time_ns(nx2_tel *tel, uint64_t gpu_ns)
{
    if (!tel)
        return;
    tel->gpu_time_ms.state = NX2_TEL_AVAILABLE;
    tel->gpu_time_ms.value = nx2_tel_ns_to_ms(gpu_ns);
}

void nx2_tel_clear_gpu_time(nx2_tel *tel)
{
    if (!tel)
        return;
    tel->gpu_time_ms = unavailable_f64();
}

uint64_t nx2_tel_vk_timestamp_delta_ns(uint64_t start_ticks, uint64_t end_ticks,
                                       float timestamp_period_ns,
                                       uint32_t timestamp_valid_bits)
{
    uint64_t mask;
    uint64_t delta;
    double ns;

    if (timestamp_valid_bits == 0 || timestamp_period_ns <= 0.0f)
        return 0;
    if (timestamp_valid_bits >= 64)
        mask = ~0ull;
    else
        mask = (1ull << timestamp_valid_bits) - 1ull;

    start_ticks &= mask;
    end_ticks &= mask;
    if (end_ticks >= start_ticks)
        delta = end_ticks - start_ticks;
    else
        delta = (mask - start_ticks) + end_ticks + 1ull;

    ns = (double)delta * (double)timestamp_period_ns;
    if (ns < 0.0)
        return 0;
    return (uint64_t)(ns + 0.5);
}

static int default_memory_reader(void *user, uint64_t *out_bytes)
{
    (void)user;
    if (!out_bytes)
        return -1;

#if defined(__SWITCH__)
    {
        u64 used = 0;
        Result rc = svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        if (R_FAILED(rc))
            return -1;
        *out_bytes = used;
        return 0;
    }
#elif defined(__linux__)
    {
        FILE *fp;
        unsigned long size_pages = 0;
        unsigned long resident_pages = 0;
        long page;

        fp = fopen("/proc/self/statm", "r");
        if (!fp)
            return -1;
        if (fscanf(fp, "%lu %lu", &size_pages, &resident_pages) != 2) {
            fclose(fp);
            return -1;
        }
        fclose(fp);
        page = sysconf(_SC_PAGESIZE);
        if (page <= 0)
            return -1;
        *out_bytes = (uint64_t)resident_pages * (uint64_t)page;
        return 0;
    }
#else
    (void)out_bytes;
    return -1;
#endif
}

void nx2_tel_poll_memory(nx2_tel *tel)
{
    uint64_t bytes = 0;
    int rc;

    if (!tel)
        return;

    if (tel->memory_fn)
        rc = tel->memory_fn(tel->memory_user, &bytes);
    else
        rc = default_memory_reader(NULL, &bytes);

    if (rc != 0) {
        tel->process_memory_bytes = unavailable_u64();
        return;
    }
    tel->process_memory_bytes.state = NX2_TEL_AVAILABLE;
    tel->process_memory_bytes.value = bytes;
}

static void copy_history_oldest(nx2_tel *tel)
{
    uint32_t i;
    uint32_t start;

    if (tel->history_count == 0)
        return;
    if (tel->history_count < tel->history_cap)
        start = 0;
    else
        start = tel->history_head;

    for (i = 0; i < tel->history_count; i++) {
        uint32_t idx = start + i;
        if (idx >= tel->history_cap)
            idx -= tel->history_cap;
        tel->scratch_ns[i] = tel->history_ns[idx];
    }
}

void nx2_tel_snapshot(nx2_tel *tel, nx2_tel_stats *out)
{
    uint32_t n;

    if (!tel || !out)
        return;

    memset(out, 0, sizeof(*out));
    out->frame_count = tel->frame_count;
    out->history_count = tel->history_count;
    out->slow_frames = tel->slow_frames;
    out->dropped_frames = tel->dropped_frames;
    out->cpu_prepare_ms = nx2_tel_ns_to_ms(tel->last_cpu_prepare_ns);
    out->gpu_time_ms = tel->gpu_time_ms;
    out->process_memory_bytes = tel->process_memory_bytes;
    out->cpu_clock_hz = unavailable_f64();
    out->gpu_clock_hz = unavailable_f64();
    out->emc_clock_hz = unavailable_f64();
    out->soc_temp_c = unavailable_f64();
    out->pcb_temp_c = unavailable_f64();
    out->skin_temp_c = unavailable_f64();
    out->fan_level = unavailable_f64();
    out->gpu_load_pct = unavailable_f64();

    if (tel->history_count == 0)
        return;

    n = tel->history_count;
    copy_history_oldest(tel);
    nx2_tel_sort_u64(tel->scratch_ns, n);

    out->instant_fps = nx2_tel_fps_from_ns(tel->last_frame_ns);
    if (tel->history_sum_ns > 0)
        out->average_fps = ((double)n * 1000000000.0) / (double)tel->history_sum_ns;
    out->low_1pct_fps = nx2_tel_low_fps_sorted(tel->scratch_ns, n, 0.01);
    out->low_01pct_fps = nx2_tel_low_fps_sorted(tel->scratch_ns, n, 0.001);
    out->frame_time_ms = nx2_tel_ns_to_ms(tel->last_frame_ns);
    out->min_frame_time_ms = nx2_tel_ns_to_ms(tel->scratch_ns[0]);
    out->max_frame_time_ms = nx2_tel_ns_to_ms(tel->scratch_ns[n - 1u]);
    out->p50_frame_time_ms =
        nx2_tel_ns_to_ms(nx2_tel_percentile_sorted_ns(tel->scratch_ns, n, 50.0));
    out->p95_frame_time_ms =
        nx2_tel_ns_to_ms(nx2_tel_percentile_sorted_ns(tel->scratch_ns, n, 95.0));
    out->p99_frame_time_ms =
        nx2_tel_ns_to_ms(nx2_tel_percentile_sorted_ns(tel->scratch_ns, n, 99.0));
}

uint64_t nx2_tel_history_ns(const nx2_tel *tel, uint32_t index)
{
    uint32_t start;
    uint32_t idx;

    if (!tel || index >= tel->history_count)
        return 0;
    if (tel->history_count < tel->history_cap)
        start = 0;
    else
        start = tel->history_head;
    idx = start + index;
    if (idx >= tel->history_cap)
        idx -= tel->history_cap;
    return tel->history_ns[idx];
}
