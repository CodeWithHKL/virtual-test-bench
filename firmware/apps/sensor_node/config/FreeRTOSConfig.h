/*
 * FreeRTOSConfig.h - Kernel configuration for the sensor node.
 * Unused features are off to save flash and RAM.
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* ---- Scheduler ------------------------------------------------------------ */
#define configCPU_CLOCK_HZ                       25000000UL
#define configTICK_RATE_HZ                       1000      /* 1 ms per tick */
#define configUSE_PREEMPTION                     1         
#define configUSE_TIME_SLICING                   1
#define configMAX_PRIORITIES                     5
#define configMINIMAL_STACK_SIZE                 128       /* words (4 bytes each) */
#define configMAX_TASK_NAME_LEN                  12
#define configTICK_TYPE_WIDTH_IN_BITS            TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                  1

/* ---- Memory ----------------------------------------------------------------- */
/* No heap. RAM use is fixed at link time and can't fail or fragment at runtime. */
#define configSUPPORT_STATIC_ALLOCATION          1
#define configSUPPORT_DYNAMIC_ALLOCATION         0
#define configKERNEL_PROVIDED_STATIC_MEMORY      1         /* kernel supplies the idle task's memory */

/* ---- Features -------------------------------------------------------------- */
#define configUSE_MUTEXES                        1
#define configUSE_RECURSIVE_MUTEXES              0
#define configUSE_COUNTING_SEMAPHORES            0
#define configUSE_TASK_NOTIFICATIONS             1
#define configUSE_STREAM_BUFFERS                 1
#define configUSE_EVENT_GROUPS                   1
#define configUSE_TIMERS                         0
#define configUSE_CO_ROUTINES                    0
#define configQUEUE_REGISTRY_SIZE                0
#define configUSE_TRACE_FACILITY                 0
#define configUSE_IDLE_HOOK                      0
#define configUSE_TICK_HOOK                      0
#define configUSE_MALLOC_FAILED_HOOK             0

/* ---- Safety checks --------------------------------------------------------- */
/* On every context switch, check the stack pointer and the guard pattern. */
#define configCHECK_FOR_STACK_OVERFLOW           2

void vtb_assert_failed(const char *file, int line);
#define configASSERT(x)  do { if (!(x)) { vtb_assert_failed(__FILE__, __LINE__); } } while (0)

/* ---- Interrupt priorities (Cortex-M) ------------------------------------- */
/*
 * Lower is more urgent. The tick and PendSV run at the least urgent level.
 * Interrupts at 0xA0 or above (numerically) may call the FromISR functions
 * and get masked in critical sections. More urgent ones must not call the RTOS.
 */
#define configKERNEL_INTERRUPT_PRIORITY          0xFF
#define configMAX_SYSCALL_INTERRUPT_PRIORITY     0xA0

/* 0xC0 >= 0xA0, so the UART ISR may call FromISR functions. */
#define VTB_IRQ_PRIORITY_UART                    0xC0

/* ---- Optional API functions ------------------------------------------------- */
#define INCLUDE_vTaskDelay                       1
#define INCLUDE_xTaskDelayUntil                  1
#define INCLUDE_vTaskSuspend                     1
#define INCLUDE_uxTaskGetStackHighWaterMark      1
#define INCLUDE_xTaskGetSchedulerState           1
#define INCLUDE_xTaskGetCurrentTaskHandle        1
#define INCLUDE_vTaskDelete                      0
#define INCLUDE_vTaskPrioritySet                 0
#define INCLUDE_uxTaskPriorityGet                0

/* ---- Port handlers ----------------------------------------------------------- */
/* Give the port's handlers the CMSIS names used in startup.c. */
#define vPortSVCHandler     SVC_Handler
#define xPortPendSVHandler  PendSV_Handler
#define xPortSysTickHandler SysTick_Handler

#endif /* FREERTOS_CONFIG_H */
