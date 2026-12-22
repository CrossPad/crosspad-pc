/**
 * @file fibers.cpp
 * @brief Threads in the browser, which has one: std::thread, condition
 *        variables and sleeps on Emscripten fibers (needs -sASYNCIFY).
 *
 * A fiber runs until it waits. main()'s is the scheduler: whenever it waits
 * itself it gives every fiber that can go on its turn, and hands the page its
 * event loop back once none can, or for a frame's time. A mutex needs nothing.
 * What the page calls while main() sleeps is on no fiber and cannot wait.
 */
#include <emscripten.h>
#include <emscripten/fiber.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>
#include <pthread.h>
#include <vector>

namespace {

constexpr size_t   kStack = 1024 * 1024, kAsyncStack = 512 * 1024;
constexpr unsigned kSleepMs = 4;
constexpr double   kFrameMs = 16;

struct Free { void operator()(void* p) const { std::free(p); } };
/// 16 bytes: the wasm ABI's stack alignment, which compiled code relies on; malloc() gives 8.
std::unique_ptr<void, Free> stack(size_t bytes) { return std::unique_ptr<void, Free>(aligned_alloc(16, bytes)); }

struct Fiber {
    emscripten_fiber_t ctx;
    std::unique_ptr<void, Free> stack, asyncStack;
    void* (*fn)(void*) = nullptr;
    void* arg = nullptr;
    void* ret = nullptr;
    const void* waitsFor = nullptr;   ///< what signal() names
    double due = 0;                   ///< goes on then at the latest
    bool done = false, detached = false;

    bool ready() const { return due <= emscripten_get_now(); }
};

Fiber  s_main;
Fiber* s_running = &s_main;
std::vector<std::unique_ptr<Fiber>> s_fibers;
bool   s_inPage = false;
double s_slept = 0;

void switchTo(Fiber* next)
{
    Fiber* prev = s_running;
    s_running = next;
    emscripten_fiber_swap(&prev->ctx, &next->ctx);
}

/// The running fiber waits for @p what until @p due. Was it signalled?
bool wait(const void* what, double due)
{
    Fiber* self = s_running;
    self->waitsFor = what;
    self->due = due;
    if (self != &s_main) {
        switchTo(&s_main);
        return !self->waitsFor;
    }
    if (!self->asyncStack) {
        self->asyncStack = stack(kAsyncStack);
        emscripten_fiber_init_from_current_context(&self->ctx, self->asyncStack.get(), kAsyncStack);
    }
    for (;;) {
        bool ran = false;
        for (size_t i = 0; i < s_fibers.size(); ++i) {
            if (!s_fibers[i]->ready()) continue;
            switchTo(s_fibers[i].get());
            ran = true;
        }
        s_fibers.erase(std::remove_if(s_fibers.begin(), s_fibers.end(),
                                      [](const auto& f) { return f->done && f->detached; }), s_fibers.end());
        if ((ran || self->ready()) && emscripten_get_now() - s_slept < kFrameMs) {
            if (self->ready()) break;
            continue;
        }
        s_inPage = true;
        emscripten_sleep(kSleepMs);
        s_inPage = false;
        s_slept = emscripten_get_now();
        if (self->ready()) break;
    }
    return !self->waitsFor;
}

void signal(const void* what)
{
    auto go = [what](Fiber& f) { if (f.waitsFor == what) { f.waitsFor = nullptr; f.due = 0; } };
    go(s_main);
    for (auto& f : s_fibers) go(*f);
}

[[noreturn]] void end(void* ret)
{
    Fiber* self = s_running;
    self->ret = ret;
    self->done = true;
    signal(self);
    for (;;) wait(nullptr, INFINITY);
}

double ms(const timespec& t) { return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

} // namespace

/* The linker sends these C library calls here (CMakeLists.txt, --wrap). */
extern "C" {

int __real_nanosleep(const timespec* req, timespec* rem);
int __wrap_nanosleep(const timespec* req, timespec* rem)
{
    if (s_inPage) return __real_nanosleep(req, rem);
    wait(nullptr, emscripten_get_now() + ms(*req));
    if (rem) *rem = {};
    return 0;
}

int __wrap_sched_yield(void)
{
    if (!s_inPage) wait(nullptr, 0);
    return 0;
}

pthread_t __wrap_pthread_self(void) { return (pthread_t)s_running; }

int __wrap_pthread_create(pthread_t* out, const pthread_attr_t*, void* (*fn)(void*), void* arg)
{
    auto f = std::make_unique<Fiber>();
    f->fn = fn;
    f->arg = arg;
    f->stack = stack(kStack);
    f->asyncStack = stack(kAsyncStack);
    if (!f->stack || !f->asyncStack) return EAGAIN;
    emscripten_fiber_init(&f->ctx, [](void* p) { end(static_cast<Fiber*>(p)->fn(static_cast<Fiber*>(p)->arg)); },
                          f.get(), f->stack.get(), kStack, f->asyncStack.get(), kAsyncStack);
    *out = (pthread_t)f.get();
    s_fibers.push_back(std::move(f));
    return 0;
}

int __wrap_pthread_join(pthread_t th, void** ret)
{
    auto* f = (Fiber*)th;
    if (!f->done && s_inPage) return EDEADLK;
    while (!f->done) wait(f, INFINITY);
    if (ret) *ret = f->ret;
    f->detached = true;
    return 0;
}

int __wrap_pthread_detach(pthread_t th)
{
    ((Fiber*)th)->detached = true;
    return 0;
}

void __wrap_pthread_exit(void* ret) { end(ret); }

int __wrap_pthread_cond_timedwait(pthread_cond_t* cond, pthread_mutex_t*, const timespec* until)
{
    timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    const double left = until ? ms(*until) - ms(now) : INFINITY;
    if (s_inPage) {   // a real wait, and nobody to end it
        if (!until) { fprintf(stderr, "the page waits for a thread\n"); abort(); }
        const timespec t = {(time_t)(left / 1000), (long)(fmod(left, 1000) * 1e6)};
        if (left > 0) __real_nanosleep(&t, nullptr);
        return ETIMEDOUT;
    }
    return wait(cond, emscripten_get_now() + left) ? 0 : ETIMEDOUT;
}
int __wrap_pthread_cond_wait(pthread_cond_t* cond, pthread_mutex_t* m)
{
    return __wrap_pthread_cond_timedwait(cond, m, nullptr);
}
int __wrap_pthread_cond_signal(pthread_cond_t* cond) { signal(cond); return 0; }
int __wrap_pthread_cond_broadcast(pthread_cond_t* cond) { signal(cond); return 0; }

} // extern "C"
