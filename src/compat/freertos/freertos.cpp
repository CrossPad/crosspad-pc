/**
 * @file freertos.cpp
 * @brief See FreeRTOS.h.
 *
 * One lock for all of it: it is held for a few instructions, and whoever ends
 * a task finds it in whatever it waits for.
 */

#include "FreeRTOS.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <system_error>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <pthread.h>
#endif

struct CpTask {
    std::thread thread;
    std::thread::id id;
    char name[16];
    std::condition_variable* waitsFor = nullptr;
    std::condition_variable notified;
    uint32_t notifications = 0;
    bool ending = false;   ///< asked to, by who joins it then
    bool done = false;
};

struct CpQueue {
    std::vector<uint8_t> items;
    const size_t length, itemSize;
    size_t first = 0, count = 0;
    std::condition_variable changed;

    CpQueue(size_t len, size_t size) : items(len * size), length(len), itemSize(size) {}
    uint8_t* at(size_t i) { return items.data() + (first + i) % length * itemSize; }
};

namespace {

using Lock = std::unique_lock<std::mutex>;
struct TaskEnds {};

std::mutex s_lock;
std::vector<std::unique_ptr<CpTask>> s_tasks;
bool s_over = false;

CpTask* current()
{
    for (const auto& t : s_tasks)
        if (t->id == std::this_thread::get_id()) return t.get();
    return nullptr;
}

[[noreturn]] void endSelf()
{
#ifdef __EMSCRIPTEN__
    pthread_exit(nullptr);   // no exceptions there; a fiber's stack is just dropped
#else
    throw TaskEnds();
#endif
}

/// Waits on @p cv until @p ready, for @p ticks at most. Is it?
template <typename Ready>
bool wait(Lock& lock, std::condition_variable& cv, TickType_t ticks, Ready ready)
{
    if (ready() || !ticks) return ready();
    CpTask* self = current();
    const auto over = [&] { return ready() || (self && self->ending); };
    if (self) self->waitsFor = &cv;
    if (ticks == portMAX_DELAY) cv.wait(lock, over);
    else cv.wait_for(lock, std::chrono::milliseconds(ticks), over);
    if (self) self->waitsFor = nullptr;
    // A destructor on the way out gets no for an answer.
    if (!ready() && self && self->ending && !std::uncaught_exceptions()) endSelf();
    return ready();
}

void run(CpTask* self, TaskFunction_t fn, void* arg)
{
    { Lock created(s_lock); }
#if defined(__linux__)
    pthread_setname_np(pthread_self(), self->name);
#elif defined(__APPLE__)
    pthread_setname_np(self->name);
#endif
    try {
        fn(arg);
    } catch (const TaskEnds&) {
    }
    Lock lock(s_lock);
    self->done = true;
}

void askToEnd(CpTask& task)
{
    task.ending = true;
    if (task.waitsFor) task.waitsFor->notify_all();
}

/// Out of the list, what @p which says.
template <typename Which>
std::vector<std::unique_ptr<CpTask>> take(Which which)
{
    const auto it = std::stable_partition(s_tasks.begin(), s_tasks.end(), [&](const auto& t) { return !which(*t); });
    std::vector<std::unique_ptr<CpTask>> out(std::make_move_iterator(it), std::make_move_iterator(s_tasks.end()));
    s_tasks.erase(it, s_tasks.end());
    return out;
}

BaseType_t send(CpQueue* q, const void* item, TickType_t ticks, bool front)
{
    Lock lock(s_lock);
    if (!wait(lock, q->changed, ticks, [q] { return q->count < q->length; })) return pdFALSE;
    if (front) q->first = (q->first + q->length - 1) % q->length;
    if (q->itemSize) std::memcpy(q->at(front ? 0 : q->count), item, q->itemSize);
    ++q->count;
    q->changed.notify_all();
    return pdTRUE;
}

} // namespace

/* ── Tasks ─────────────────────────────────────────────────────────────── */

BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t, void* arg, UBaseType_t, TaskHandle_t* out)
{
    Lock lock(s_lock);
    for (auto& t : take([](const CpTask& t) { return t.done && !t.ending; })) t->thread.join();
    if (s_over) return pdFAIL;
    auto task = std::make_unique<CpTask>();
    std::snprintf(task->name, sizeof(task->name), "%s", name ? name : "task");
    try {
        task->thread = std::thread(run, task.get(), fn, arg);
    } catch (const std::system_error&) {
        return pdFAIL;
    }
    task->id = task->thread.get_id();
    if (out) *out = task.get();
    s_tasks.push_back(std::move(task));
    return pdPASS;
}

void vTaskDelete(TaskHandle_t task)
{
    Lock lock(s_lock);
    if (!task || task == current()) {
        lock.unlock();
        endSelf();
    }
    if (std::none_of(s_tasks.begin(), s_tasks.end(), [task](const auto& t) { return t.get() == task; })) return;
    askToEnd(*task);
    lock.unlock();
    task->thread.join();
    lock.lock();
    take([task](const CpTask& t) { return &t == task; });
}

void vTaskDelay(TickType_t ms)
{
    std::condition_variable never;
    Lock lock(s_lock);
    wait(lock, never, ms, [] { return false; });
}

BaseType_t xTaskNotifyGive(TaskHandle_t task)
{
    Lock lock(s_lock);
    ++task->notifications;
    task->notified.notify_all();
    return pdPASS;
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks)
{
    Lock lock(s_lock);
    CpTask* self = current();
    if (!self || !wait(lock, self->notified, ticks, [self] { return self->notifications > 0; })) return 0;
    const uint32_t was = self->notifications;
    self->notifications = clear ? 0 : was - 1;
    return was;
}

TaskHandle_t xTaskGetCurrentTaskHandle()
{
    Lock lock(s_lock);
    return current();
}

void vTaskEndScheduler()
{
    {
        Lock lock(s_lock);
        s_over = true;
        for (auto& t : s_tasks) askToEnd(*t);
    }
    for (auto& t : s_tasks) t->thread.join();   // the list stands: nothing adds to it any more
    Lock lock(s_lock);
    s_tasks.clear();
}

/* ── Queues ────────────────────────────────────────────────────────────── */

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize) { return new CpQueue(length, itemSize); }
void vQueueDelete(QueueHandle_t queue)
{
    { Lock left(s_lock); }   // by who last used it
    delete queue;
}
BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks) { return send(q, item, ticks, false); }
BaseType_t xQueueSendToFront(QueueHandle_t q, const void* item, TickType_t ticks) { return send(q, item, ticks, true); }

BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t ticks)
{
    Lock lock(s_lock);
    if (!wait(lock, q->changed, ticks, [q] { return q->count > 0; })) return pdFALSE;
    if (q->itemSize) std::memcpy(item, q->at(0), q->itemSize);
    q->first = (q->first + 1) % q->length;
    --q->count;
    q->changed.notify_all();
    return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q)
{
    Lock lock(s_lock);
    return (UBaseType_t)q->count;
}

void xQueueReset(QueueHandle_t q)
{
    Lock lock(s_lock);
    q->count = 0;
    q->changed.notify_all();
}
