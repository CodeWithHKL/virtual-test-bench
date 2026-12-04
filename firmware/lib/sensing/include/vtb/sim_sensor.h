/*
 * vtb/sim_sensor.h - Simulated sensor with injectable faults.
 *
 * Stands in for an I2C/SPI driver. Produces a slow triangle wave plus noise.
 * Portable C99, also built into the PC unit tests.
 */
#ifndef VTB_SIM_SENSOR_H
#define VTB_SIM_SENSOR_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Healthy signal shape, in milli-units. */
typedef struct {
    int32_t base;             /* centre value */
    int32_t wave_amplitude;   /* +/- swing of the slow triangle wave */
    uint32_t wave_period_ms;  /* time for one full wave */
    int32_t noise_amplitude;  /* +/- random noise on every sample */
} sim_sensor_profile_t;

typedef struct {
    const sim_sensor_profile_t *profile;
    uint32_t rng_state;       /* xorshift32, so runs are repeatable */
    uint8_t fault_mode;       /* VTB_FAULT_* from vtb/messages.h */
    int32_t fault_param;
    int32_t drift_offset;     /* accumulated by VTB_FAULT_DRIFT */
    int32_t last_value;
    uint32_t last_read_ms;
    bool has_last;
} sim_sensor_t;

void sim_sensor_init(sim_sensor_t *sensor, const sim_sensor_profile_t *profile, uint32_t seed);

/* Returns false for an unknown mode. */
bool sim_sensor_set_fault(sim_sensor_t *sensor, uint8_t mode, int32_t param);

/* Returns false when VTB_FAULT_OFFLINE is set, leaving *value unchanged. */
bool sim_sensor_read(sim_sensor_t *sensor, uint32_t now_ms, int32_t *value);

#ifdef __cplusplus
}
#endif

#endif /* VTB_SIM_SENSOR_H */
