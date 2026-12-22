#include "nx2/telemetry.h"

#include <math.h>

double nx2_tel_ns_to_ms(uint64_t ns)
{
    return (double)ns / 1000000.0;
}

double nx2_tel_fps_from_ns(uint64_t ns)
{
    if (ns == 0)
        return 0.0;
    return 1000000000.0 / (double)ns;
}

static void swap_u64(uint64_t *a, uint64_t *b)
{
    uint64_t tmp = *a;
    *a = *b;
    *b = tmp;
}

static void heap_sift(uint64_t *values, uint32_t start, uint32_t end)
{
    uint32_t root = start;
    while (root * 2u + 1u <= end) {
        uint32_t child = root * 2u + 1u;
        uint32_t swap = root;
        if (values[swap] < values[child])
            swap = child;
        if (child + 1u <= end && values[swap] < values[child + 1u])
            swap = child + 1u;
        if (swap == root)
            return;
        swap_u64(&values[root], &values[swap]);
        root = swap;
    }
}

void nx2_tel_sort_u64(uint64_t *values, uint32_t count)
{
    uint32_t start;
    uint32_t end;

    if (!values || count < 2)
        return;

    start = count / 2u;
    while (start > 0) {
        start--;
        heap_sift(values, start, count - 1u);
    }
    end = count - 1u;
    while (end > 0) {
        swap_u64(&values[end], &values[0]);
        end--;
        heap_sift(values, 0, end);
    }
}

uint64_t nx2_tel_percentile_sorted_ns(const uint64_t *sorted, uint32_t count,
                                      double percentile_0_to_100)
{
    double rank;
    uint32_t index;

    if (!sorted || count == 0)
        return 0;
    if (percentile_0_to_100 <= 0.0)
        return sorted[0];
    if (percentile_0_to_100 >= 100.0)
        return sorted[count - 1u];

    /* Nearest-rank: rank = ceil(p/100 * n), 1-based. */
    rank = ceil((percentile_0_to_100 / 100.0) * (double)count);
    if (rank < 1.0)
        rank = 1.0;
    index = (uint32_t)rank - 1u;
    if (index >= count)
        index = count - 1u;
    return sorted[index];
}

double nx2_tel_low_fps_sorted(const uint64_t *sorted_ascending, uint32_t count,
                              double fraction)
{
    uint32_t nslow;
    uint32_t i;
    uint64_t sum = 0;
    double mean_ns;

    if (!sorted_ascending || count == 0 || fraction <= 0.0)
        return 0.0;

    nslow = (uint32_t)ceil(fraction * (double)count);
    if (nslow < 1u)
        nslow = 1u;
    if (nslow > count)
        nslow = count;

    for (i = count - nslow; i < count; i++)
        sum += sorted_ascending[i];

    mean_ns = (double)sum / (double)nslow;
    if (mean_ns <= 0.0)
        return 0.0;
    return 1000000000.0 / mean_ns;
}
