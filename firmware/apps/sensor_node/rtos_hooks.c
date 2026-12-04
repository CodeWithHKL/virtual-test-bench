/*
 * rtos_hooks.c - Functions FreeRTOS calls when something goes badly wrong.
 */
#include "FreeRTOS.h"
#include "task.h"

#include "console.h"
#include "fault.h"
#include "semihosting.h"

/* Called by configASSERT() (see FreeRTOSConfig.h). */
void vtb_assert_failed(const char *file, int line)
{
    taskDISABLE_INTERRUPTS();
    console_puts("\n[assert] failed at ");
    console_puts(file);
    console_puts(":");
    console_put_u32((uint32_t)line);
    fault_halt("assertion failed", VTB_EXIT_ASSERT);
}

/* Memory next to the stack may already be corrupt, so just report and stop. */
void vApplicationStackOverflowHook(TaskHandle_t task, char *task_name)
{
    (void)task;
    taskDISABLE_INTERRUPTS();
    console_puts("\n[rtos] stack overflow in task: ");
    console_puts(task_name);
    fault_halt("stack overflow", VTB_EXIT_ASSERT);
}
