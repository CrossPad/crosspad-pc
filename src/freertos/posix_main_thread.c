/**
 * @file posix_main_thread.c
 * @brief See posix_main_thread.h.
 */

#include "posix_main_thread.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"

static void *(*s_entry)(void *);
static void *s_arg;
static int s_adopt;

void cp_main_thread_adopt_next_task(void)
{
    s_adopt = 1;
}

/* The port's pthread_create(). */
int cp_port_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                           void *(*entry)(void *), void *arg)
{
    pthread_attr_t big;
    int ret;

    if (s_adopt) {
        s_adopt = 0;
        s_entry = entry;
        s_arg = arg;
        *thread = pthread_self();
        return 0;
    }
    (void)attr;   /* the port's is a default one */
    /* macOS gives a new thread 512 KB; tasks have Linux's 8 MB. */
    pthread_attr_init(&big);
    pthread_attr_setstacksize(&big, 8 * 1024 * 1024);
    ret = pthread_create(thread, &big, entry, arg);
    pthread_attr_destroy(&big);
    return ret;
}

static void *scheduler_thread(void *unused)
{
    (void)unused;
    vTaskStartScheduler();
    return NULL;
}

void cp_main_thread_run(void)
{
    pthread_t scheduler;

    if (s_entry == NULL || pthread_create(&scheduler, NULL, scheduler_thread, NULL) != 0) {
        fprintf(stderr, "cannot start the scheduler beside the main thread\n");
        exit(1);
    }
    s_entry(s_arg);   /* waits there until the scheduler resumes the task */
}
