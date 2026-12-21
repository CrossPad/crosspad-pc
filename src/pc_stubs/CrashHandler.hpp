/**
 * @file CrashHandler.hpp
 * @brief A backtrace for a simulator that crashes.
 *
 * On SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGABRT: the signal, the faulting
 * address, the thread's name (a FreeRTOS task carries its own) and its stack
 * go to stderr and are appended to `<profile>/crash.log`; then the signal is
 * raised again, so the exit status and a core dump are what they were.
 * Linux only, a no-op elsewhere and under AddressSanitizer (which reports
 * more than this does).
 */
#pragma once

/// Call once, before the first thread. @p logPath may be empty: stderr only.
void pc_install_crash_handler(const char* logPath);
