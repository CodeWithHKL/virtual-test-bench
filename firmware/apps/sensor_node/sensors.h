/*
 * sensors.h - Sensor task. Samples every sensor at 10 Hz, runs diagnostics
 * and keeps the latest reading of each.
 */
#ifndef VTB_SENSORS_H
#define VTB_SENSORS_H

#include <stdbool.h>
#include <stdint.h>

#include "FreeRTOS.h"

typedef struct {
    int32_t value;          /* milli-units */
    uint8_t status;         /* VTB_STATUS_* */
    uint32_t timestamp_ms;  /* when it was sampled */
    uint32_t sample_count;
} sensor_reading_t;

void sensors_init(void);

/* Thread-safe accessors. Return false for an invalid sensor id or mode. */
bool sensors_get(uint8_t id, sensor_reading_t *out);
bool sensors_set_fault(uint8_t id, uint8_t mode, int32_t param);

/* Fault injection that makes the sensor task spin forever. */
void sensors_request_hang(void);

uint32_t sensors_total_samples(void);
UBaseType_t sensors_stack_free_words(void);

#endif /* VTB_SENSORS_H */
