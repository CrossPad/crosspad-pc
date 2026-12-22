/**
 * @file ShutdownSignals.cpp
 * @brief See ShutdownSignals.hpp.
 *
 * A POSIX handler runs on whichever thread the kernel picks, in the middle of
 * whatever that thread was doing -- inside malloc, or holding a lock. So it
 * only writes the signal's number to a pipe, and a thread of its own goes on
 * from there as ordinary code. (Windows' C runtime calls it on such a thread.)
 */

#include "pc_stubs/ShutdownSignals.hpp"
#include "crosspad_app.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace {

std::atomic<int> s_signal{0};

void quit_by(int sig)
{
    s_signal = sig;
    printf("[PC] %s — shutting down\n", sig == SIGINT ? "SIGINT" : "SIGTERM");
    crosspad_app_quit();
    std::this_thread::sleep_for(std::chrono::seconds(5));
    crosspad_app_shutdown();   // the LVGL thread hangs
    pc_end_process(1);
}

} // namespace

void pc_end_process(int code)
{
    std::fflush(nullptr);
    if (const int sig = s_signal) {
        std::signal(sig, SIG_DFL);
        std::raise(sig);
    }
    std::_Exit(code);
}

#ifdef _MSC_VER

void pc_install_shutdown_signals()
{
    std::signal(SIGINT, quit_by);
    std::signal(SIGTERM, quit_by);
}

#else

#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

#include <SDL.h>

namespace {

int s_pipe[2] = {-1, -1};
volatile sig_atomic_t s_signals = 0;

/* Async-signal-safe only: write(), _exit(). */
void on_signal(int sig)
{
    if (++s_signals > 1) _exit(128 + sig);   // a second one: the shutdown hangs, go
    const int saved = errno;
    const unsigned char b = static_cast<unsigned char>(sig);
    (void)!write(s_pipe[1], &b, 1);
    errno = saved;
}

} // namespace

void pc_install_shutdown_signals()
{
    /* SDL would install its own SIGINT/SIGTERM handlers in SDL_Init(); they
     * turn the signal into an SDL_QUIT that only a running LVGL loop sees. */
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");

    std::signal(SIGPIPE, SIG_IGN);

    if (pipe(s_pipe) != 0) {   // not pipe2(): macOS has none
        perror("[PC] shutdown signal pipe");
        return;
    }
    fcntl(s_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(s_pipe[1], F_SETFD, FD_CLOEXEC);
    std::thread([] {
        unsigned char sig = 0;
        while (read(s_pipe[0], &sig, 1) < 0 && errno == EINTR) {}
        if (sig) quit_by(sig);
    }).detach();

    struct sigaction sa = {};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}

#endif
