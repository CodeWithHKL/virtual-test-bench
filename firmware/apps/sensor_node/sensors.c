/*
 * sensors.c - Sensor task.
 *
 * Runs every 100 ms. Readings are shared with the comm task through a
 * mutex-protected table.
 */
#include "sensors.h"

#include "semphr.h"
#include "task.h"

#include "vtb/messages.h"
#include "vtb/sensor_diag.h"
#include "vtb/sim_sensor.h"

#include "log.h"
#include "supervisor.h"

#define SENSOR_PERIOD_MS     100u
#define SENSOR_PRIORITY      3
#define SENSOR_STACK_WORDS   256u

/* Healthy signal shape of each simulated sensor (milli-units). */
static const sim_sensor_profile_t k_profiles[VTB_SENSOR_COUNT] = {
    [VTB_SENSOR_TEMPERATURE] = { .base = 25000, .wave_amplitude = 2000, .wave_period_ms = 60000, .noise_amplitude = 50 },
    [VTB_SENSOR_HUMIDITY]    = { .base = 55000, .wave_amplitude = 5000, .wave_period_ms = 90000, .noise_amplitude = 200 },
    [VTB_SENSOR_SUPPLY]      = { .base = 3300,  .wave_amplitude = 0,    .wave_period_ms = 0,     .noise_amplitude = 10 },
};

/* What each sensor can physically report, and how fast it can change. */
static const sensor_diag_limits_t k_limits[VTB_SENSOR_COUNT] = {
    [VTB_SENSOR_TEMPERATURE] = { .min = -40000, .max = 125000, .max_step = 5000,  .stuck_samples = 20 },
    [VTB_SENSOR_HUMIDITY]    = { .min = 0,      .max = 100000, .max_step = 10000, .stuck_samples = 20 },
    [VTB_SENSOR_SUPPLY]      = { .min = 3000,   .max = 3600,   .max_step = 200,   .stuck_samples = 20 },
};

static const char *const k_names[VTB_SENSOR_COUNT] = { "temperature", "humidity", "supply" };

static const char *status_name(uint8_t status)
{
    switch (status) {
    case VTB_STATUS_OK:           return "OK";
    case VTB_STATUS_NOT_READY:    return "NOT_READY";
    case VTB_STATUS_OFFLINE:      return "OFFLINE";
    case VTB_STATUS_OUT_OF_RANGE: return "OUT_OF_RANGE";
    case VTB_STATUS_SPIKE:        return "SPIKE";
    case VTB_STATUS_STUCK:        return "STUCK";
    default:                      return "?";
    }
}

/* Everything below is protected by s_lock. */
static sim_sensor_t s_sim[VTB_SENSOR_COUNT];
static sensor_diag_t s_diag[VTB_SENSOR_COUNT];
static sensor_reading_t s_readings[VTB_SENSOR_COUNT];
static uint32_t s_total_samples;

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_storage;

static volatile bool s_hang_requested;

static TaskHandle_t s_task;
static StaticTask_t s_task_tcb;
static StackType_t s_task_stack[SENSOR_STACK_WORDS];

static void sample_all(uint32_t now_ms)
{
    uint8_t old_status[VTB_SENSOR_COUNT];
    uint8_t new_status[VTB_SENSOR_COUNT];

    /* Log after releasing the lock, not while holding it. */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (uint8_t id = 0; id < VTB_SENSOR_COUNT; id++) {
        sensor_reading_t *r = &s_readings[id];
        int32_t value = r->value; /* kept if the sensor doesn't respond */
        const bool responded = sim_sensor_read(&s_sim[id], now_ms, &value);

        old_status[id] = r->status;
        r->status = sensor_diag_evaluate(&s_diag[id], responded, value);
        r->value = value;
        r->timestamp_ms = now_ms;
        r->sample_count++;
        new_status[id] = r->status;
    }
    s_total_samples++;
    xSemaphoreGive(s_lock);

    for (uint8_t id = 0; id < VTB_SENSOR_COUNT; id++) {
        if (new_status[id] != old_status[id]) {
            log_printf("sensor %s: %s -> %s", k_names[id], status_name(old_status[id]),
                       status_name(new_status[id]));
        }
    }
}

static void sensor_task(void *arg)
{
    (void)arg;
    TickType_t last_wake = xTaskGetTickCount();

    for (;;) {
        if (s_hang_requested) {
            log_printf("sensor: fault injection, entering an endless loop");
            for (;;) {
                /* Never blocks or checks in, and starves lower-priority
                 * tasks. Only the watchdog gets out of this. */
            }
        }

        sample_all((uint32_t)xTaskGetTickCount());
        supervisor_checkin(SUPERVISOR_SENSOR_TASK);
        xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
    }
}

void sensors_init(void)
{
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_storage);
    configASSERT(s_lock != NULL);

    for (uint8_t id = 0; id < VTB_SENSOR_COUNT; id++) {
        sim_sensor_init(&s_sim[id], &k_profiles[id], 0x9E3779B9u * (id + 1u));
        sensor_diag_init(&s_diag[id], &k_limits[id]);
        s_readings[id] = (sensor_reading_t){ .status = VTB_STATUS_NOT_READY };
    }

    s_task = xTaskCreateStatic(sensor_task, "sensor", SENSOR_STACK_WORDS, NULL,
                               SENSOR_PRIORITY, s_task_stack, &s_task_tcb);
    configASSERT(s_task != NULL);
}

bool sensors_get(uint8_t id, sensor_reading_t *out)
{
    if (id >= VTB_SENSOR_COUNT) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_readings[id];
    xSemaphoreGive(s_lock);
    return true;
}

bool sensors_set_fault(uint8_t id, uint8_t mode, int32_t param)
{
    if (id >= VTB_SENSOR_COUNT) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool ok = sim_sensor_set_fault(&s_sim[id], mode, param);
    xSemaphoreGive(s_lock);
    if (ok) {
        log_printf("sensor %s: fault mode %u (param %" PRIi32 ")", k_names[id], mode, param);
    }
    return ok;
}

void sensors_request_hang(void)
{
    s_hang_requested = true;
}

uint32_t sensors_total_samples(void)
{
    return s_total_samples; /* aligned 32-bit reads are atomic */
}

UBaseType_t sensors_stack_free_words(void)
{
    return uxTaskGetStackHighWaterMark(s_task);
}
