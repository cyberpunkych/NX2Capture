/**
 * @file telemetry.h
 * @brief C-compatible frame and process telemetry for nx2-capture-sdk.
 *
 * The per-frame path does not allocate and does not write to disk.
 * Optional system metrics stay unavailable until a later probe enables a
 * real source. Unavailable metrics must be displayed as unavailable; they
 * are never filled with guessed values.
 *
 * Callers own the `nx2_tel` object. Provide frame timestamps in
 * nanoseconds, or pass 0 to use the library clock.
 */
#ifndef NX2_TELEMETRY_H
#define NX2_TELEMETRY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Compile-time history capacity. Runtime capacity cannot exceed this. */
#define NX2_TEL_HISTORY_MAX 2048u

/** Default history samples kept for lows, percentiles, min, and max. */
#define NX2_TEL_HISTORY_DEFAULT 1024u

/** Default memory poll period. 0 disables automatic polling. */
#define NX2_TEL_MEMORY_POLL_FRAMES_DEFAULT 30u

typedef enum nx2_tel_metric_state {
    NX2_TEL_UNAVAILABLE = 0,
    NX2_TEL_AVAILABLE = 1
} nx2_tel_metric_state;

typedef struct nx2_tel_opt_f64 {
    int32_t state; /**< nx2_tel_metric_state */
    double value;  /**< Valid only when state == NX2_TEL_AVAILABLE */
} nx2_tel_opt_f64;

typedef struct nx2_tel_opt_u64 {
    int32_t state;
    uint64_t value;
} nx2_tel_opt_u64;

typedef struct nx2_tel_config {
    uint32_t history_capacity;       /**< 0 = NX2_TEL_HISTORY_DEFAULT */
    uint32_t target_fps;             /**< 0 = 60. Used for slow/drop tests. */
    uint32_t slow_frame_percent;     /**< 0 = 150. Slow if dt > target * pct/100. */
    uint32_t memory_poll_frames;     /**< 0 = default; UINT32_MAX disables. */
} nx2_tel_config;

/**
 * Optional process-memory reader. Return 0 and write bytes on success.
 * A non-zero return marks memory unavailable for that poll.
 */
typedef int (*nx2_tel_memory_fn)(void *user, uint64_t *out_bytes);

typedef struct nx2_tel_stats {
    uint64_t frame_count;
    uint32_t history_count;

    double instant_fps;
    double average_fps;
    double low_1pct_fps;
    double low_01pct_fps;

    double frame_time_ms;
    double min_frame_time_ms;
    double max_frame_time_ms;
    double p50_frame_time_ms;
    double p95_frame_time_ms;
    double p99_frame_time_ms;

    uint64_t slow_frames;
    uint64_t dropped_frames;

    double cpu_prepare_ms;
    nx2_tel_opt_f64 gpu_time_ms;
    nx2_tel_opt_u64 process_memory_bytes;

    nx2_tel_opt_f64 cpu_clock_hz;
    nx2_tel_opt_f64 gpu_clock_hz;
    nx2_tel_opt_f64 emc_clock_hz;
    nx2_tel_opt_f64 soc_temp_c;
    nx2_tel_opt_f64 pcb_temp_c;
    nx2_tel_opt_f64 skin_temp_c;
    nx2_tel_opt_f64 fan_level;
    nx2_tel_opt_f64 gpu_load_pct;
} nx2_tel_stats;

typedef struct nx2_tel {
    nx2_tel_config cfg;
    nx2_tel_memory_fn memory_fn;
    void *memory_user;

    uint64_t history_ns[NX2_TEL_HISTORY_MAX];
    uint64_t scratch_ns[NX2_TEL_HISTORY_MAX];
    uint32_t history_cap;
    uint32_t history_count;
    uint32_t history_head;
    uint64_t history_sum_ns;

    uint64_t frame_count;
    uint64_t last_mark_ns;
    uint64_t last_frame_ns;
    uint64_t last_cpu_prepare_ns;
    uint64_t cpu_prepare_begin_ns;
    int32_t cpu_prepare_open;
    int32_t have_mark;

    uint64_t slow_frames;
    uint64_t dropped_frames;
    uint64_t slow_threshold_ns;
    uint64_t drop_threshold_ns;

    nx2_tel_opt_f64 gpu_time_ms;
    nx2_tel_opt_u64 process_memory_bytes;
    uint32_t frames_since_memory_poll;
} nx2_tel;

/** Fill cfg with defaults. Safe to call with a stack config. */
void nx2_tel_config_defaults(nx2_tel_config *cfg);

/** Reset state. Does not allocate. cfg may be NULL for defaults. */
void nx2_tel_init(nx2_tel *tel, const nx2_tel_config *cfg);

void nx2_tel_reset(nx2_tel *tel);

void nx2_tel_set_memory_reader(nx2_tel *tel, nx2_tel_memory_fn fn, void *user);

/** Monotonic clock in nanoseconds. Returns 0 if the clock failed. */
uint64_t nx2_tel_now_ns(void);

/**
 * Record one presented frame. `now_ns` 0 uses nx2_tel_now_ns().
 * The first mark stores the origin and does not produce a sample.
 */
void nx2_tel_mark_frame(nx2_tel *tel, uint64_t now_ns);

void nx2_tel_cpu_prepare_begin(nx2_tel *tel, uint64_t now_ns);
void nx2_tel_cpu_prepare_end(nx2_tel *tel, uint64_t now_ns);

/** GPU time from the caller, already converted to nanoseconds. */
void nx2_tel_set_gpu_time_ns(nx2_tel *tel, uint64_t gpu_ns);

/** Mark GPU time unavailable without inventing a duration. */
void nx2_tel_clear_gpu_time(nx2_tel *tel);

/**
 * Convert Vulkan timestamp ticks to nanoseconds.
 * timestamp_period_ns is VkPhysicalDeviceLimits::timestampPeriod.
 */
uint64_t nx2_tel_vk_timestamp_delta_ns(uint64_t start_ticks, uint64_t end_ticks,
                                       float timestamp_period_ns,
                                       uint32_t timestamp_valid_bits);

/** Rate-limited memory poll. No-op when the interval has not elapsed. */
void nx2_tel_poll_memory(nx2_tel *tel);

/**
 * Compute a snapshot from current history. May sort an internal scratch
 * copy. Does not allocate and does not write files.
 */
void nx2_tel_snapshot(nx2_tel *tel, nx2_tel_stats *out);

/** Oldest-to-newest frame time in nanoseconds. Returns 0 if index is out of range. */
uint64_t nx2_tel_history_ns(const nx2_tel *tel, uint32_t index);

/* Pure math helpers, also used by the host unit test. */
double nx2_tel_ns_to_ms(uint64_t ns);
double nx2_tel_fps_from_ns(uint64_t ns);
void nx2_tel_sort_u64(uint64_t *values, uint32_t count);
uint64_t nx2_tel_percentile_sorted_ns(const uint64_t *sorted, uint32_t count,
                                      double percentile_0_to_100);
double nx2_tel_low_fps_sorted(const uint64_t *sorted_ascending, uint32_t count,
                              double fraction);

#ifdef __cplusplus
}
#endif

#endif /* NX2_TELEMETRY_H */
