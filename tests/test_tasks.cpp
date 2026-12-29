/** @file test_tasks.cpp  @brief FreeRTOS's API as src/compat/freertos has it: what the callers count on. */

#include <catch2/catch_test_macros.hpp>

#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace {

struct Counted {
    std::atomic<int> alive{0}, reached{0};
    SemaphoreHandle_t never = xSemaphoreCreateBinary(), started = xSemaphoreCreateBinary();
    ~Counted() { vSemaphoreDelete(never); vSemaphoreDelete(started); }
};

struct Guard {
    Counted& c;
    explicit Guard(Counted& c) : c(c) { ++c.alive; }
    /// As a lock taken back at a scope's end: no wait on the way out.
    ~Guard() noexcept(false) { xSemaphoreTake(c.never, portMAX_DELAY); --c.alive; }
};

long since(std::chrono::steady_clock::time_point t)
{
    return (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
}

} // namespace

TEST_CASE("tasks: vTaskDelete() ends another task where it waits, destructors run", "[tasks]")
{
    Counted c;
    TaskHandle_t t = nullptr;
    const TaskFunction_t waits = [](void* p) {
        auto& c = *static_cast<Counted*>(p);
        Guard g(c);
        xSemaphoreGive(c.started);
        for (;;) vTaskDelay(portMAX_DELAY);
    };
    REQUIRE(xTaskCreate(waits, "waits", 0, &c, 1, &t) == pdPASS);
    REQUIRE(xSemaphoreTake(c.started, 5000) == pdTRUE);
    CHECK(c.alive == 1);
    vTaskDelete(t);
    CHECK(c.alive == 0);
    vTaskDelete(t);   // gone already
}

TEST_CASE("tasks: vTaskDelete(nullptr) does not return, and the handle is out before the task runs", "[tasks]")
{
    struct Self { TaskHandle_t handle = nullptr; std::atomic<bool> same{false}, returned{false}; SemaphoreHandle_t done = xSemaphoreCreateBinary(); } s;
    REQUIRE(xTaskCreate([](void* p) {
        auto& s = *static_cast<Self*>(p);
        s.same = xTaskGetCurrentTaskHandle() == s.handle;
        xSemaphoreGive(s.done);
        vTaskDelete(nullptr);
        s.returned = true;
    }, "self", 0, &s, 1, &s.handle) == pdPASS);
    REQUIRE(xSemaphoreTake(s.done, 5000) == pdTRUE);
    vTaskDelete(s.handle);
    CHECK(s.same);
    CHECK_FALSE(s.returned);
    CHECK(xTaskGetCurrentTaskHandle() == nullptr);
    vSemaphoreDelete(s.done);
}

TEST_CASE("queues: in order, to the front, full, empty and reset", "[tasks]")
{
    QueueHandle_t q = xQueueCreate(3, sizeof(int));
    const auto send = [q](int v) { return xQueueSend(q, &v, 0); };
    int v = 0;
    CHECK(xQueueReceive(q, &v, 0) == pdFALSE);
    for (int round = 0; round < 2; ++round) {   // the second one past the ring's end
        CHECK(send(1) == pdTRUE);
        CHECK(send(2) == pdTRUE);
        v = 0;
        CHECK(xQueueSendToFront(q, &v, 0) == pdTRUE);
        CHECK(send(3) == pdFALSE);
        CHECK(uxQueueMessagesWaiting(q) == 3);
        for (int want : {0, 1, 2}) {
            REQUIRE(xQueueReceive(q, &v, 0) == pdTRUE);
            CHECK(v == want);
        }
        send(9);
        xQueueReset(q);
        CHECK(uxQueueMessagesWaiting(q) == 0);
    }
    const auto t = std::chrono::steady_clock::now();
    CHECK(xQueueReceive(q, &v, 30) == pdFALSE);
    CHECK(since(t) >= 30);
    vQueueDelete(q);
}

TEST_CASE("tasks: a notification wakes the task that waits, and gives add up until taken", "[tasks]")
{
    struct Seen { std::atomic<uint32_t> first{0}; std::atomic<bool> timedOut{false}; } seen;
    TaskHandle_t t = nullptr;
    REQUIRE(xTaskCreate([](void* p) {
        auto& s = *static_cast<Seen*>(p);
        vTaskDelay(30);                                  // both gives land before the take
        s.first = ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s.timedOut = ulTaskNotifyTake(pdTRUE, 10) == 0;
        vTaskDelay(portMAX_DELAY);
    }, "notified", 2048, &seen, 1, &t) == pdPASS);
    xTaskNotifyGive(t);
    xTaskNotifyGive(t);
    const auto start = std::chrono::steady_clock::now();     // a busy machine may stall the task
    while (!seen.timedOut && since(start) < 5000) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(seen.first == 2);
    CHECK(seen.timedOut);
    vTaskDelete(t);
}

TEST_CASE("semaphores: a binary one starts taken and keeps one give, a mutex starts free", "[tasks]")
{
    SemaphoreHandle_t b = xSemaphoreCreateBinary();
    CHECK(xSemaphoreTake(b, 0) == pdFALSE);
    CHECK(xSemaphoreGive(b) == pdTRUE);
    CHECK(xSemaphoreGive(b) == pdFALSE);
    CHECK(xSemaphoreTake(b, 0) == pdTRUE);
    CHECK(xSemaphoreTake(b, 0) == pdFALSE);
    vSemaphoreDelete(b);
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    CHECK(xSemaphoreTake(m, 0) == pdTRUE);
    CHECK(xSemaphoreTake(m, 0) == pdFALSE);
    vSemaphoreDelete(m);
}
