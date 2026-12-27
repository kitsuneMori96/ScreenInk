// Append-only real-usage timing log for the first stroke after the global mode hotkey.
// Path: %LOCALAPPDATA%\ScreenInk\input-timing.log (UTF-16LE, one line per completed sample).
// Logging is best effort: a missing profile directory or failed write never affects input.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>

void screenink_timing_log(uint32_t trigger, uint32_t input, uint32_t tool,
                          uint32_t key_apply_us, uint32_t key_down_us,
                          uint32_t apply_down_us, uint32_t uptime_ms) {
    WCHAR base[480];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, 480u);
    if (n == 0u || n >= 480u) return;

    WCHAR dir[512];
    int dn = wsprintfW(dir, L"%s\\ScreenInk", base);
    if (dn <= 0 || dn >= 512) return;
    (void)CreateDirectoryW(dir, NULL);

    WCHAR path[560];
    int pn = wsprintfW(path, L"%s\\input-timing.log", dir);
    if (pn <= 0 || pn >= 560) return;

    HANDLE file = CreateFileW(path, FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    WCHAR line[384];
    int len = wsprintfW(line,
        L"%04u-%02u-%02uT%02u:%02u:%02u.%03u trigger=%u input=%u tool=%u "
        L"key_apply_us=%u key_down_us=%u apply_down_us=%u uptime_ms=%u\r\n",
        (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
        (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
        (unsigned)st.wMilliseconds, (unsigned)trigger, (unsigned)input,
        (unsigned)tool, (unsigned)key_apply_us, (unsigned)key_down_us,
        (unsigned)apply_down_us, (unsigned)uptime_ms);
    if (len > 0) {
        DWORD written = 0u;
        (void)WriteFile(file, line, (DWORD)len * (DWORD)sizeof(WCHAR), &written, NULL);
    }
    CloseHandle(file);
}
