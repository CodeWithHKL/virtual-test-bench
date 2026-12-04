/*
 * comm.h - Comm task that runs the binary protocol on UART1.
 */
#ifndef VTB_COMM_H
#define VTB_COMM_H

#include "FreeRTOS.h"

void comm_init(void);
UBaseType_t comm_stack_free_words(void);

#endif /* VTB_COMM_H */
