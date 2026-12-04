/*
 * log.c - Thread-safe logging with a minimal printf.
 *
 * newlib's printf is 10-20 KB and may use the heap. This one is about 1 KB
 * and only uses the caller's stack.
 */
#include "log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "console.h"

#define LOG_LINE_MAX 128

static SemaphoreHandle_t s_mutex;
static StaticSemaphore_t s_mutex_storage;

/* Truncates silently when full. */
typedef struct {
    char *buf;
    size_t size;
    size_t len;
} out_t;

static void out_char(out_t *out, char c)
{
    if (out->len + 1u < out->size) {
        out->buf[out->len++] = c;
    }
}

static void out_padded(out_t *out, const char *s, size_t len, int width, bool left, char pad)
{
    int padding = width - (int)len;
    if (!left) {
        while (padding-- > 0) {
            out_char(out, pad);
        }
    }
    for (size_t i = 0; i < len; i++) {
        out_char(out, s[i]);
    }
    if (left) {
        while (padding-- > 0) {
            out_char(out, ' ');
        }
    }
}

static size_t format_unsigned(char *tmp, unsigned long value, unsigned base, bool upper)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[12];
    size_t n = 0;
    do {
        rev[n++] = digits[value % base];
        value /= base;
    } while (value != 0u);
    for (size_t i = 0; i < n; i++) {
        tmp[i] = rev[n - 1u - i];
    }
    return n;
}

static void format(out_t *out, const char *fmt, va_list ap)
{
    for (; *fmt != '\0'; fmt++) {
        if (*fmt != '%') {
            out_char(out, *fmt);
            continue;
        }
        fmt++;

        bool left = false;
        char pad = ' ';
        for (;; fmt++) {
            if (*fmt == '-') {
                left = true;
            } else if (*fmt == '0') {
                pad = '0';
            } else {
                break;
            }
        }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt++ - '0');
        }
        const bool is_long = (*fmt == 'l');
        if (is_long) {
            fmt++;
        }

        char tmp[13];
        size_t n;
        switch (*fmt) {
        case 'd':
        case 'i': {
            const long v = is_long ? va_arg(ap, long) : va_arg(ap, int);
            const unsigned long mag = (v < 0) ? 0ul - (unsigned long)v : (unsigned long)v;
            n = 0;
            if (v < 0) {
                tmp[n++] = '-';
            }
            n += format_unsigned(&tmp[n], mag, 10u, false);
            out_padded(out, tmp, n, width, left, pad);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            const unsigned long v = is_long ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
            n = format_unsigned(tmp, v, (*fmt == 'u') ? 10u : 16u, *fmt == 'X');
            out_padded(out, tmp, n, width, left, pad);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL) {
                s = "(null)";
            }
            size_t len = 0;
            while (s[len] != '\0') {
                len++;
            }
            out_padded(out, s, len, width, left, ' ');
            break;
        }
        case 'c':
            tmp[0] = (char)va_arg(ap, int);
            out_padded(out, tmp, 1u, width, left, ' ');
            break;
        case '%':
            out_char(out, '%');
            break;
        case '\0':
            return; /* format string ended after '%' */
        default:
            out_char(out, '%');
            out_char(out, *fmt);
            break;
        }
    }
}

static void appendf(out_t *out, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    format(out, fmt, ap);
    va_end(ap);
}

void log_init(void)
{
    s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_storage);
    configASSERT(s_mutex != NULL);
}

void log_printf(const char *fmt, ...)
{
    char line[LOG_LINE_MAX];
    out_t out = { .buf = line, .size = sizeof line, .len = 0 };

    /* seconds.milliseconds since boot */
    const uint32_t ms = (uint32_t)xTaskGetTickCount();
    appendf(&out, "[%5" PRIu32 ".%03" PRIu32 "] ", ms / 1000u, ms % 1000u);

    va_list ap;
    va_start(ap, fmt);
    format(&out, fmt, ap);
    va_end(ap);
    line[out.len] = '\0';

    const bool rtos_running = xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
    if (rtos_running) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
    }
    console_puts(line);
    console_puts("\n");
    if (rtos_running) {
        xSemaphoreGive(s_mutex);
    }
}
