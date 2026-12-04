/*
 * main.c - Sensor node firmware (FreeRTOS).
 *
 *   Task         Priority  Period     Job
 *   supervisor   4 (high)  <=300 ms   feeds the watchdog if all tasks checked in
 *   sensor       3         100 ms     samples sensors, runs diagnostics
 *   comm         2         on demand  binary protocol on UART1, telemetry
 *   idle         0         -          runs when nothing else needs the CPU
 *
 * UART0 carries the text log and UART1 the binary protocol to the PC.
 */
#include "FreeRTOS.h"
#include "task.h"

#include "comm.h"
#include "console.h"
#include "fault.h"
#include "log.h"
#include "reset.h"
#include "semihosting.h"
#include "sensors.h"
#include "supervisor.h"

int main(void)
{
    reset_init();
    console_init();
    log_init();

    log_printf("Virtual Test Bench sensor node v%s", VTB_VERSION);
    log_printf("boot #%" PRIu32 ", last reset: %s", reset_boot_count(),
               reset_reason_name(reset_last_reason()));

    sensors_init();
    comm_init();
    supervisor_init();

    log_printf("starting scheduler");
    vTaskStartScheduler();

    /* Only reached if the scheduler could not start. */
    fault_halt("scheduler returned", VTB_EXIT_ASSERT);
}
