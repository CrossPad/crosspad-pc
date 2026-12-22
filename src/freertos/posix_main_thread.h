/**
 * @file posix_main_thread.h
 * @brief A FreeRTOS task on the process's first thread (POSIX port).
 *
 * Cocoa creates windows and reads events on that thread only, and aborts the
 * process otherwise, so on macOS the task that owns the SDL window runs there.
 * The kernel's port gives every task a thread of its own; it is built with its
 * pthread_create() renamed to the one here (CMakeLists.txt), which hands it the
 * calling thread for one task, and the scheduler moves to a new thread.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** The task created next gets the calling thread, not a new one. */
void cp_main_thread_adopt_next_task(void);

/** In place of vTaskStartScheduler(): starts it elsewhere and becomes the
 *  adopted task. Does not return. */
void cp_main_thread_run(void);

#ifdef __cplusplus
}
#endif
