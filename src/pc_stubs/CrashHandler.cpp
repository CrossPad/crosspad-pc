/**
 * @file CrashHandler.cpp
 * @brief See CrashHandler.hpp.
 */

#include "CrashHandler.hpp"

#if defined(__SANITIZE_ADDRESS__)
#define CP_NO_CRASH_HANDLER 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CP_NO_CRASH_HANDLER 1
#endif
#endif

#if defined(_WIN32) && !defined(CP_NO_CRASH_HANDLER)

#include <windows.h>
#include <dbghelp.h>
#include <signal.h>

#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

char s_logPath[1024];   // UTF-8, as the process's code page is (crosspad.manifest)
char s_dumpPath[1024];  // beside it, the last crash only

struct Crash {
    EXCEPTION_POINTERS* info;
    DWORD tid;
};

/* On a thread of its own: after a stack overflow the crashing one has no room. */
DWORD WINAPI write_report(void* arg)
{
    const Crash& crash = *static_cast<const Crash*>(arg);
    const EXCEPTION_RECORD& rec = *crash.info->ExceptionRecord;

    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(rec.ExceptionAddress), &mod))
        GetModuleFileNameA(mod, name, sizeof(name));
    const char* base = strrchr(name, '\\');

    char text[512];
    snprintf(text, sizeof(text), "\n=== CRASH exception 0x%08lx at %s+0x%llx tid %lu pid %lu time %lld ===\n",
             rec.ExceptionCode, base ? base + 1 : name,
             static_cast<unsigned long long>(static_cast<char*>(rec.ExceptionAddress) -
                                             reinterpret_cast<char*>(mod)),
             crash.tid, GetCurrentProcessId(), static_cast<long long>(time(nullptr)));
    fputs(text, stderr);
    fflush(stderr);
    if (FILE* log = fopen(s_logPath, "a")) {
        fputs(text, log);
        fclose(log);
    }

    const HANDLE file = CreateFileA(s_dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION ex = {crash.tid, crash.info, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal, &ex,
                          nullptr, nullptr);
        CloseHandle(file);
    }
    return 0;
}

LONG WINAPI on_crash(EXCEPTION_POINTERS* info)
{
    static LONG once = 0;
    if (InterlockedExchange(&once, 1) == 0) {
        Crash crash = {info, GetCurrentThreadId()};
        if (const HANDLE t = CreateThread(nullptr, 0, write_report, &crash, 0, nullptr)) {
            WaitForSingleObject(t, 10000);
            CloseHandle(t);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;  // ends the process with the exception's code
}

/* abort() (an assert) ends the process without asking the filter. */
void on_abort(int)
{
    RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr);
}

}  // namespace

void pc_install_crash_handler(const char* logPath)
{
    if (!logPath || strlen(logPath) + 8 >= sizeof(s_dumpPath)) return;
    strcpy(s_logPath, logPath);
    strcpy(s_dumpPath, logPath);
    char* sep = strrchr(s_dumpPath, '/');
    strcpy(sep ? sep + 1 : s_dumpPath, "crash.dmp");
    SetUnhandledExceptionFilter(on_crash);
    signal(SIGABRT, on_abort);
}

#elif !defined(__linux__) || defined(CP_NO_CRASH_HANDLER)

void pc_install_crash_handler(const char*) {}

#else

#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace {

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
constexpr int kMaxFrames = 64;

char s_logPath[512];
char s_altStack[64 * 1024];

/* Async-signal-safe text: no printf, no allocation. */
void put(int fd, const char* s) {
    size_t n = strlen(s);
    while (n) {
        const ssize_t w = write(fd, s, n);
        if (w <= 0) return;
        s += w;
        n -= static_cast<size_t>(w);
    }
}

void put_num(int fd, unsigned long long v, unsigned base) {
    char buf[24];
    char* p = buf + sizeof(buf) - 1;
    *p = '\0';
    do {
        *--p = "0123456789abcdef"[v % base];
        v /= base;
    } while (v);
    put(fd, p);
}

void report(int fd, int sig, const siginfo_t* info, void* const* frames, int count) {
    char name[17] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    put(fd, "\n=== CRASH signal ");
    put_num(fd, static_cast<unsigned>(sig), 10);
    put(fd, " code ");
    put_num(fd, static_cast<unsigned>(info->si_code), 10);
    put(fd, " addr 0x");
    put_num(fd, reinterpret_cast<uintptr_t>(info->si_addr), 16);
    put(fd, " thread '");
    put(fd, name);
    put(fd, "' tid ");
    put_num(fd, static_cast<unsigned long long>(syscall(SYS_gettid)), 10);
    put(fd, " pid ");
    put_num(fd, static_cast<unsigned long long>(getpid()), 10);
    put(fd, " time ");
    put_num(fd, static_cast<unsigned long long>(time(nullptr)), 10);
    put(fd, " ===\n");
    backtrace_symbols_fd(frames, count, fd);
    put(fd, "=== end of crash report ===\n");
}

void on_crash(int sig, siginfo_t* info, void*) {
    /* SA_RESETHAND: a fault in here, and the raise below, are the default's. */
    void* frames[kMaxFrames];
    const int count = backtrace(frames, kMaxFrames);
    report(STDERR_FILENO, sig, info, frames, count);
    if (s_logPath[0]) {
        const int fd = open(s_logPath, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd >= 0) {
            report(fd, sig, info, frames, count);
            close(fd);
        }
    }
    raise(sig);
}

} // namespace

void pc_install_crash_handler(const char* logPath) {
    if (logPath && strlen(logPath) < sizeof(s_logPath)) strcpy(s_logPath, logPath);

    /* The first backtrace() loads libgcc, which allocates: not in the handler. */
    void* prime[2];
    backtrace(prime, 2);

    /* The main thread's only; the others have the 8 MB a pthread starts with. */
    stack_t ss = {};
    ss.ss_sp = s_altStack;
    ss.ss_size = sizeof(s_altStack);
    sigaltstack(&ss, nullptr);

    struct sigaction sa = {};
    sa.sa_sigaction = on_crash;
    /* The tick and the port's switch signal stay out while the report is
     * written, so the crashing task is not swapped out half way through. */
    sigfillset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND | SA_NODEFER;
    for (int sig : kSignals) sigaction(sig, &sa, nullptr);
}

#endif
