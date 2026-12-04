/*
 * supervisor.c - Task health monitor that feeds the hardware watchdog.
 */
#include "supervisor.h"

#include <stdbool.h>

#include "event_groups.h"
#include "task.h"

#include "log.h"
#include "watchdog.h"

/*
 * The watchdog barks 500 ms after the last feed and resets 500 ms later.
 * Tasks check in at least every 100 ms, so a healthy system feeds that often.
 */
#define WATCHDOG_TIMEOUT_MS     500u
#define CHECKIN_WINDOW_MS       300u

#define SUPERVISOR_PRIORITY     (configMAX_PRIORITIES - 1)  /* highest */
#define SUPERVISOR_STACK_WORDS  256u

static EventGroupHandle_t s_checkins;
static StaticEventGroup_t s_checkins_storage;

static TaskHandle_t s_task;
static StaticTask_t s_task_tcb;
static StackType_t s_task_stack[SUPERVISOR_STACK_WORDS];

static void supervisor_task(void *arg)
{
    (void)arg;
    bool reported = false;

    watchdog_start(WATCHDOG_TIMEOUT_MS);
    log_printf("supervisor: watchdog armed (%" PRIu32 " ms)", (uint32_t)WATCHDOG_TIMEOUT_MS);

    for (;;) {
        /* Wait until every task has checked in, or the window runs out.
         * Bits are cleared on exit, so each window starts fresh. */
        const EventBits_t bits = xEventGroupWaitBits(s_checkins, SUPERVISOR_ALL_TASKS,
                                                     pdTRUE, pdTRUE,
                                                     pdMS_TO_TICKS(CHECKIN_WINDOW_MS));
        if ((bits & SUPERVISOR_ALL_TASKS) == SUPERVISOR_ALL_TASKS) {
            watchdog_feed();
            if (reported) {
                log_printf("supervisor: all tasks healthy again");
                reported = false;
            }
        } else if (!reported) {
            /* Skip the feed and let the watchdog reset us unless things recover. */
            log_printf("supervisor: missed check-in from%s%s, withholding watchdog feed",
                       (bits & SUPERVISOR_SENSOR_TASK) ? "" : " sensor",
                       (bits & SUPERVISOR_COMM_TASK) ? "" : " comm");
            reported = true;
        }
    }
}

void supervisor_init(void)
{
    s_checkins = xEventGroupCreateStatic(&s_checkins_storage);
    s_task = xTaskCreateStatic(supervisor_task, "supervisor", SUPERVISOR_STACK_WORDS, NULL,
                               SUPERVISOR_PRIORITY, s_task_stack, &s_task_tcb);
    configASSERT(s_checkins != NULL && s_task != NULL);
}

void supervisor_checkin(uint32_t task_bit)
{
    xEventGroupSetBits(s_checkins, (EventBits_t)task_bit);
}

UBaseType_t supervisor_stack_free_words(void)
{
    return uxTaskGetStackHighWaterMark(s_task);
}
