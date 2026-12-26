#include "kernel.h"
#include "drivers.h"

/* GOROS Günlükleme Sistemi */

static log_level_t current_log_level = LOG_LEVEL_INFO;

static const char* level_names[] =
{
    "TRACE",
    "DEBUG",
    "INFO",
    "WARN",
    "ERROR",
    "FATAL"
};

void logging_initialize(void)
{
    const char* configured = config_get("system.loglevel", "info");

    current_log_level = LOG_LEVEL_INFO;

    if (configured == NULL)
        return;

    if (strcmp(configured, "trace") == 0)
        current_log_level = LOG_LEVEL_TRACE;
    else if (strcmp(configured, "debug") == 0)
        current_log_level = LOG_LEVEL_DEBUG;
    else if (strcmp(configured, "warn") == 0)
        current_log_level = LOG_LEVEL_WARN;
    else if (strcmp(configured, "error") == 0)
        current_log_level = LOG_LEVEL_ERROR;
    else if (strcmp(configured, "fatal") == 0)
        current_log_level = LOG_LEVEL_FATAL;
}

void logging_set_level(log_level_t level)
{
    current_log_level = level;
}

log_level_t logging_get_level(void)
{
    return current_log_level;
}

const char* logging_level_name(log_level_t level)
{
    if ((int)level < 0 || (int)level > LOG_LEVEL_FATAL)
        return "UNKNOWN";

    return level_names[level];
}

void logging_log(log_level_t level, const char* format, ...)
{
    if (level < current_log_level || format == NULL)
        return;

    char message[256];
    char final[320];
    va_list args;

    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    uint64_t ticks = scheduler_get_ticks();

    snprintf(final, sizeof(final), "[%llu.%03llu] [%s] %s\n",
             ticks / 1000, ticks % 1000,
             logging_level_name(level), message);

    /* Kernel logs go to QEMU serial (COM1), never to the desktop framebuffer. */
    for (size_t i = 0; final[i] != '\0'; i++)
        serial_putc(final[i]);
}
