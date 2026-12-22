/**
 * @file port.c
 * @brief FreeRTOS's POSIX port, asleep while every task waits.
 *
 * The port ticks by a thread that signals the running task 1000 times a
 * second, also when no task has anything to do. Here the idle task stops that
 * thread and sleeps until the next task is due (FreeRTOS's tickless idle), or
 * until another thread calls pc_idle_wake().
 */

#include <pthread.h>
#include <stdbool.h>
#include <unistd.h>

static int tick_pause(useconds_t us);

/* The port's one usleep() is the tick thread's. */
#define usleep tick_pause
#include "../../../FreeRTOS/portable/ThirdParty/GCC/Posix/port.c"
#undef usleep

#include "port_idle.h"

#include <fcntl.h>
#include <poll.h>

static pthread_mutex_t s_tickLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  s_tickCond = PTHREAD_COND_INITIALIZER;
static bool            s_ticking  = true;

static int tick_pause(useconds_t us)
{
    usleep(us);
    pthread_mutex_lock(&s_tickLock);
    while (!s_ticking) pthread_cond_wait(&s_tickCond, &s_tickLock);
    pthread_mutex_unlock(&s_tickLock);
    return 0;
}

static void set_ticking(bool on)
{
    pthread_mutex_lock(&s_tickLock);
    s_ticking = on;
    if (on) pthread_cond_signal(&s_tickCond);
    pthread_mutex_unlock(&s_tickLock);
}

/* A byte in the pipe is a wake nobody has seen yet. */
static int            s_pipe[2] = {-1, -1};
static pthread_once_t s_pipeOnce = PTHREAD_ONCE_INIT;
static bool           s_slept;

static void open_pipe(void)
{
    if (pipe(s_pipe) != 0) return;
    for (int i = 0; i < 2; ++i) {
        fcntl(s_pipe[i], F_SETFL, O_NONBLOCK);
        fcntl(s_pipe[i], F_SETFD, FD_CLOEXEC);
    }
}

void pc_idle_wake(void)
{
    pthread_once(&s_pipeOnce, open_pipe);
    (void)!write(s_pipe[1], "", 1);
}

bool pc_idle_woken(void)
{
    char    buf[64];
    ssize_t n = read(s_pipe[0], buf, sizeof(buf));
    /* Ticking, with a task due within a tick: wait for that tick. */
    if (!s_slept) usleep(portTICK_RATE_MICROSECONDS);
    s_slept = false;
    return n > 0;
}

/* The idle task, the scheduler suspended: nothing runs before @p ticks have
 * gone by, except what pc_idle_wake() asks for. */
void vPortSuppressTicksAndSleep(TickType_t ticks)
{
    pthread_once(&s_pipeOnce, open_pipe);
    vPortDisableInterrupts();
    if (eTaskConfirmSleepModeStatus() != eAbortSleep) {
        set_ticking(false);
        const uint64_t start = prvGetTimeNs();
        struct pollfd  fd    = {s_pipe[0], POLLIN, 0};
        poll(&fd, 1, ticks > 1000 ? 1000 : (int)(ticks * portTICK_PERIOD_MS));
        const uint64_t gone = (prvGetTimeNs() - start) / (portTICK_RATE_MICROSECONDS * 1000ULL);
        vTaskStepTick(gone < ticks ? (TickType_t)gone : ticks);
        s_slept = true;
        set_ticking(true);
    }
    vPortEnableInterrupts();
}
