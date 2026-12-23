/*
 * Logging helpers shared by the GUI and the CLI.
 */
#include "app.h"
#include <stdarg.h>
#include <stdio.h>

void mo_log(MoLogFn log, void *ctx, const WCHAR *fmt, ...)
{
    WCHAR buf[1024];
    va_list ap;
    if (!log) {
        return;
    }
    va_start(ap, fmt);
    _vsnwprintf(buf, 1023, fmt, ap);
    va_end(ap);
    buf[1023] = 0;
    log(ctx, buf);
}

void report_error(LaunchReport *rep, const WCHAR *fmt, ...)
{
    va_list ap;
    int index;
    if (!rep || rep->errorCount >= MO_MAX_ERRORS) {
        return;
    }
    index = rep->errorCount++;
    va_start(ap, fmt);
    _vsnwprintf(rep->errors[index], MO_ERROR_TEXT_LEN - 1, fmt, ap);
    va_end(ap);
    rep->errors[index][MO_ERROR_TEXT_LEN - 1] = 0;
}

void log_console_line(const WCHAR *line)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    char utf8[8192];
    int n;
    DWORD written;

    if (!out || out == INVALID_HANDLE_VALUE || !line) {
        return;
    }
    n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, (int)sizeof(utf8) - 2, NULL, NULL);
    if (n <= 0) {
        return;
    }
    n--; /* drop the terminating NUL */
    if (n + 2 > (int)sizeof(utf8)) {
        n = (int)sizeof(utf8) - 2;
    }
    utf8[n++] = '\r';
    utf8[n++] = '\n';
    WriteFile(out, utf8, (DWORD)n, &written, NULL);
}

void log_console(void *ctx, const WCHAR *line)
{
    (void)ctx;
    log_console_line(line);
}
