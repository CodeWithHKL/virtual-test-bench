/*
 * supervisor.h - Task health monitor that feeds the hardware watchdog.
 *
 * Each monitored task checks in regularly and the watchdog is only fed when
 * all of them have. A timer ISR would keep feeding even with every task hung.
 */
#ifndef VTB_SUPERVISOR_H
#define VTB_SUPERVISOR_H

#include <stdint.h>

#include "FreeRTOS.h"

/* One bit per monitored task. */
#define SUPERVISOR_SENSOR_TASK  (1u << 0)
#define SUPERVISOR_COMM_TASK    (1u << 1)
#define SUPERVISOR_ALL_TASKS    (SUPERVISOR_SENSOR_TASK | SUPERVISOR_COMM_TASK)

void supervisor_init(void);
void supervisor_checkin(uint32_t task_bit);
UBaseType_t supervisor_stack_free_words(void);

#endif /* VTB_SUPERVISOR_H */
