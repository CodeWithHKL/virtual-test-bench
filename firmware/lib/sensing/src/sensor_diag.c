/*
 * sensor_diag.c - Plausibility checks for sensor readings.
 */
#include "vtb/sensor_diag.h"

#include "vtb/messages.h"

void sensor_diag_init(sensor_diag_t *diag, const sensor_diag_limits_t *limits)
{
    *diag = (sensor_diag_t){ .limits = limits };
}

uint8_t sensor_diag_evaluate(sensor_diag_t *diag, bool responded, int32_t value)
{
    const sensor_diag_limits_t *lim = diag->limits;

    if (!responded) {
        return VTB_STATUS_OFFLINE;
    }

    /* Track repeats first so the history stays right on every path. */
    if (diag->has_previous && value == diag->previous) {
        if (diag->same_count < UINT16_MAX) {
            diag->same_count++;
        }
    } else {
        diag->same_count = 0;
    }

    /* 64-bit so two extreme int32 values can't overflow. */
    const int64_t step = diag->has_previous ? (int64_t)value - diag->previous : 0;
    const bool had_previous = diag->has_previous;
    diag->previous = value;
    diag->has_previous = true;

    if (value < lim->min || value > lim->max) {
        return VTB_STATUS_OUT_OF_RANGE;
    }
    if (had_previous && (step > lim->max_step || step < -(int64_t)lim->max_step)) {
        return VTB_STATUS_SPIKE;
    }
    /* N identical samples are N - 1 repeats. */
    if (lim->stuck_samples > 1u && diag->same_count + 1u >= lim->stuck_samples) {
        return VTB_STATUS_STUCK;
    }
    return VTB_STATUS_OK;
}
