/*
 * vtb/sensor_diag.h - Plausibility checks for sensor readings.
 *
 *   range   outside the sensor's measuring range           -> OUT_OF_RANGE
 *   rate    jumped more in one sample than is plausible    -> SPIKE
 *   stuck   same value for too many samples in a row       -> STUCK
 *
 * Portable C99, also built into the PC unit tests.
 */
#ifndef VTB_SENSOR_DIAG_H
#define VTB_SENSOR_DIAG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t min;                /* valid range, inclusive */
    int32_t max;
    int32_t max_step;           /* largest plausible change between two samples */
    uint16_t stuck_samples;     /* identical samples in a row before STUCK */
} sensor_diag_limits_t;

typedef struct {
    const sensor_diag_limits_t *limits;
    int32_t previous;
    uint16_t same_count;        /* consecutive samples equal to the previous one */
    bool has_previous;
} sensor_diag_t;

void sensor_diag_init(sensor_diag_t *diag, const sensor_diag_limits_t *limits);

/* Returns a VTB_STATUS_* value. Pass responded = false if the sensor didn't answer. */
uint8_t sensor_diag_evaluate(sensor_diag_t *diag, bool responded, int32_t value);

#ifdef __cplusplus
}
#endif

#endif /* VTB_SENSOR_DIAG_H */
