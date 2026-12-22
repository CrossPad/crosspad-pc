/**
 * @file port_idle.h
 * @brief The idle task's sleep on Linux and macOS (port.c).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/// End the idle task's sleep, if it sleeps: pc_idle_woken() is true on its next
/// pass. From any thread.
void pc_idle_wake(void);

/// The idle hook's: a pc_idle_wake() came since the last call. Waits for the
/// next tick when a task is due too soon to sleep for.
bool pc_idle_woken(void);

#ifdef __cplusplus
}
#endif
