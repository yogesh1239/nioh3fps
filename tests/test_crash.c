#include "../src/crash.c"
#include <assert.h>

HMODULE g_self;
uintptr_t g_base;
wchar_t g_outdir[MAX_PATH];
void log_printf(const char *fmt, ...) { (void)fmt; }
void path_sanitize(const wchar_t *in, char *out, size_t n) { (void)in; (void)out; (void)n; }
void writer_request_dump(const char *why) { (void)why; }
void writer_flush_wait(DWORD ms) { (void)ms; }

/* Simulate shutdown after the request but before the dump completes. */
static DWORD WINAPI stop_worker(LPVOID arg)
{
    (void)arg;
    return WaitForSingleObject(g_evt_dump, 3000);
}

int main(void)
{
    CONTEXT ctx = {0};
    EXCEPTION_RECORD rec = {0};
    EXCEPTION_POINTERS ep = { &rec, &ctx };
    rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    rec.ExceptionRecord = &rec;
    ctx.ContextFlags = CONTEXT_ALL | CONTEXT_XSTATE;
    crash_add_range(100, 10, "test");
    g_evt_dump = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_evt_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, stop_worker, NULL, 0, &g_dump_tid);
    assert(g_evt_dump && g_evt_done && g_thread);
    assert(veh(&ep) == EXCEPTION_CONTINUE_SEARCH && !g_once);
    ctx.Rip = 101;
    ULONGLONG start = GetTickCount64();
    assert(veh(&ep) == EXCEPTION_CONTINUE_SEARCH && g_once);
    assert(GetTickCount64() - start < 5000);
    assert(WaitForSingleObject(g_thread, 0) == WAIT_OBJECT_0);
    ctx.Rip = rec.ExceptionCode = 0;
    assert(g_ep.ContextRecord->Rip == 101 && g_ep.ContextRecord->ContextFlags == CONTEXT_ALL);
    assert(g_ep.ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION);
    assert(!g_ep.ExceptionRecord->ExceptionRecord);
    CloseHandle(g_thread);
    CloseHandle(g_evt_done);
    CloseHandle(g_evt_dump);
    puts("TEST_CRASH: PASS");
    return 0;
}
