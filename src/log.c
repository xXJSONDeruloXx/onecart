#include "log.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *logfile;
static int log_sync;   /* a debug boot may be reset at any moment: every line goes to the card at once */

double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void log_open(const char *path)
{
    pthread_mutex_lock(&log_lock);
    logfile = fopen(path, "w");
    log_sync = getenv("ONECART_DEBUG") != NULL;
    pthread_mutex_unlock(&log_lock);
}

void log_close(void)
{
    pthread_mutex_lock(&log_lock);
    if (logfile) fclose(logfile);
    logfile = NULL;
    pthread_mutex_unlock(&log_lock);
}

static void log_line(const char *prefix, const char *fmt, va_list ap, int newline)
{
    pthread_mutex_lock(&log_lock);
    if (logfile) {
        fprintf(logfile, "[%8.3f] %s", now(), prefix);
        vfprintf(logfile, fmt, ap);
        if (newline) fputc('\n', logfile);
        fflush(logfile);
        if (log_sync) fsync(fileno(logfile));
    }
    pthread_mutex_unlock(&log_lock);
}

void logm(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    log_line("", fmt, ap, 1);
    va_end(ap);
}

void log_core(const char *fmt, va_list ap)
{
    log_line("core: ", fmt, ap, 0);
}
