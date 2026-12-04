/*
 * sim_sensor.c - Simulated sensor with injectable faults.
 */
#include "vtb/sim_sensor.h"

#include "vtb/messages.h"

/* xorshift32. Never returns 0. */
static uint32_t next_random(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

/* Uniform random integer in [-amplitude, +amplitude]. */
static int32_t random_in_range(uint32_t *state, int32_t amplitude)
{
    if (amplitude <= 0) {
        return 0;
    }
    const uint32_t span = (uint32_t)amplitude * 2u + 1u;
    return (int32_t)(next_random(state) % span) - amplitude;
}

/* Integer only, since the M3 has no FPU. */
static int32_t triangle_wave(uint32_t now_ms, uint32_t period_ms, int32_t amplitude)
{
    if (period_ms == 0u || amplitude == 0) {
        return 0;
    }
    const int64_t phase = now_ms % period_ms;
    const int64_t period = period_ms;
    const int64_t a = amplitude;
    const int64_t value = (phase < period / 2) ? (4 * a * phase / period - a)
                                               : (3 * a - 4 * a * phase / period);
    return (int32_t)value;
}

void sim_sensor_init(sim_sensor_t *sensor, const sim_sensor_profile_t *profile, uint32_t seed)
{
    *sensor = (sim_sensor_t){
        .profile = profile,
        .rng_state = (seed != 0u) ? seed : 0x12345678u,
        .fault_mode = VTB_FAULT_NONE,
    };
}

bool sim_sensor_set_fault(sim_sensor_t *sensor, uint8_t mode, int32_t param)
{
    if (mode > VTB_FAULT_SENSOR_MAX) {
        return false;
    }
    sensor->fault_mode = mode;
    sensor->fault_param = param;
    sensor->drift_offset = 0;
    return true;
}

bool sim_sensor_read(sim_sensor_t *sensor, uint32_t now_ms, int32_t *value)
{
    const sim_sensor_profile_t *p = sensor->profile;
    const uint32_t elapsed_ms = sensor->has_last ? (now_ms - sensor->last_read_ms) : 0u;
    sensor->last_read_ms = now_ms;

    if (sensor->fault_mode == VTB_FAULT_OFFLINE) {
        return false;
    }
    if (sensor->fault_mode == VTB_FAULT_STUCK && sensor->has_last) {
        *value = sensor->last_value; /* frozen */
        return true;
    }

    int32_t v;
    if (sensor->fault_mode == VTB_FAULT_FORCED_VALUE) {
        v = sensor->fault_param;
    } else {
        v = p->base + triangle_wave(now_ms, p->wave_period_ms, p->wave_amplitude) +
            random_in_range(&sensor->rng_state, p->noise_amplitude);

        if (sensor->fault_mode == VTB_FAULT_NOISY) {
            v += random_in_range(&sensor->rng_state, sensor->fault_param);
        } else if (sensor->fault_mode == VTB_FAULT_DRIFT) {
            sensor->drift_offset += (int32_t)((int64_t)sensor->fault_param * elapsed_ms / 1000);
            v += sensor->drift_offset;
        }
    }

    sensor->last_value = v;
    sensor->has_last = true;
    *value = v;
    return true;
}
