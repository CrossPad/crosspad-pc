/**
 * @file GuiThread.cpp
 * @brief See GuiThread.hpp.
 */

#include "pc_stubs/GuiThread.hpp"
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "freertos/posix/port_idle.h"
#endif

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#ifdef CROSSPAD_WRAP_LV_ASYNC
extern "C" lv_result_t __real_lv_async_call(lv_async_cb_t cb, void* user);
#define LV_ASYNC_CALL_DIRECT __real_lv_async_call
#else
#define LV_ASYNC_CALL_DIRECT lv_async_call
#endif

namespace pc_gui {

namespace {

struct Posted {
    lv_async_cb_t cb;
    void*         user;
};

std::thread::id   s_guiThread;
std::atomic<bool> s_bound{false};

std::mutex          s_mutex;
std::vector<Posted> s_posted;

} // namespace

void runPosted()
{
    std::vector<Posted> batch;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        batch.swap(s_posted);
    }
    for (const Posted& p : batch) p.cb(p.user);
}

void bindThread()
{
    s_guiThread = std::this_thread::get_id();
    s_bound.store(true, std::memory_order_release);
}

bool onGuiThread()
{
    return s_bound.load(std::memory_order_acquire) &&
           std::this_thread::get_id() == s_guiThread;
}

void post(lv_async_cb_t cb, void* user)
{
    if (!cb) return;
    /* Before bindThread() there is no other thread to race: the LVGL task is
     * still in lv_init(). */
    if (onGuiThread() || !s_bound.load(std::memory_order_acquire)) {
        LV_ASYNC_CALL_DIRECT(cb, user);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_posted.push_back({cb, user});
    }
    wake();
}

void post(std::function<void()> fn)
{
    post([](void* user) {
        std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(user));
        (*f)();
    }, new std::function<void()>(std::move(fn)));
}

void background(std::function<void()> fn)
{
#ifdef __EMSCRIPTEN__
    fn();
#else
    std::thread(std::move(fn)).detach();
#endif
}

void wake()
{
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    pc_idle_wake();
#endif
}

} // namespace pc_gui

#ifdef CROSSPAD_WRAP_LV_ASYNC
extern "C" lv_result_t __wrap_lv_async_call(lv_async_cb_t cb, void* user)
{
    pc_gui::post(cb, user);
    return LV_RESULT_OK;
}
#endif
