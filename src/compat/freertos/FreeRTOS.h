/**
 * @file FreeRTOS.h
 * @brief FreeRTOS's API on the computer's own threads: what the simulator and
 *        the board's code in it use, and nothing else (freertos.cpp).
 *
 * Tasks run in parallel, as on the board's two cores; stack size, priority and
 * core are the system's to choose. A task ends where it waits: another one's
 * vTaskDelete() and vTaskEndScheduler() unwind it out of the call it waits in,
 * or of its next one that would have to.
 */
#pragma once

#include <cstdint>
#include <mutex>

struct CpTask;
struct CpQueue;

using BaseType_t = int;
using UBaseType_t = unsigned;
using TickType_t = uint32_t;
using StackType_t = uint8_t;
using TaskHandle_t = CpTask*;
using QueueHandle_t = CpQueue*;
using SemaphoreHandle_t = CpQueue*;   // a queue of items of no size, as in the kernel
using TaskFunction_t = void (*)(void*);
using portMUX_TYPE = std::mutex;

#define pdFALSE 0
#define pdTRUE 1
#define pdFAIL pdFALSE
#define pdPASS pdTRUE
#define portMAX_DELAY UINT32_MAX
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define configSTACK_DEPTH_TYPE uint32_t
#define configMAX_PRIORITIES 5
#define tskNO_AFFINITY 0x7FFFFFFF
#define portMUX_INITIALIZER_UNLOCKED {}
#define portENTER_CRITICAL(mux) (mux)->lock()
#define portEXIT_CRITICAL(mux) (mux)->unlock()
#define taskENTER_CRITICAL(mux) portENTER_CRITICAL(mux)
#define taskEXIT_CRITICAL(mux) portEXIT_CRITICAL(mux)

/* ── Tasks ─────────────────────────────────────────────────────────────── */

BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack, void* arg, UBaseType_t priority,
                       TaskHandle_t* out);
/// nullptr: the calling task, and it does not return. Another one has ended when it returns.
void vTaskDelete(TaskHandle_t task);
void vTaskDelay(TickType_t ms);
/// Only the calling task (nullptr), until it is ended.
inline void vTaskSuspend(TaskHandle_t) { vTaskDelay(portMAX_DELAY); }
BaseType_t xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks);
TaskHandle_t xTaskGetCurrentTaskHandle();
/// Every task ended and joined, and no new one from here. Not from a task.
void vTaskEndScheduler();

/* ── Queues ────────────────────────────────────────────────────────────── */

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize);
void vQueueDelete(QueueHandle_t queue);
BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t wait);
BaseType_t xQueueSendToFront(QueueHandle_t queue, const void* item, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t wait);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t queue);
void xQueueReset(QueueHandle_t queue);

/* ── Semaphores ────────────────────────────────────────────────────────── */

inline SemaphoreHandle_t xSemaphoreCreateBinary() { return xQueueCreate(1, 0); }
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t s) { return xQueueSend(s, nullptr, 0); }
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait) { return xQueueReceive(s, nullptr, wait); }
inline SemaphoreHandle_t xSemaphoreCreateMutex()
{
    SemaphoreHandle_t s = xSemaphoreCreateBinary();
    xSemaphoreGive(s);
    return s;
}
inline void vSemaphoreDelete(SemaphoreHandle_t s) { vQueueDelete(s); }

/* ── ESP-IDF's additions: no cores to pin to, no kinds of memory ───────── */

inline BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t stack, void* arg,
                                          UBaseType_t priority, TaskHandle_t* out, BaseType_t)
{
    return xTaskCreate(fn, name, stack, arg, priority, out);
}
inline BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t fn, const char* name, uint32_t stack, void* arg,
                                                  UBaseType_t priority, TaskHandle_t* out, BaseType_t, unsigned)
{
    return xTaskCreate(fn, name, stack, arg, priority, out);
}
inline void vTaskDeleteWithCaps(TaskHandle_t task) { vTaskDelete(task); }
inline QueueHandle_t xQueueCreateWithCaps(UBaseType_t length, UBaseType_t itemSize, unsigned)
{
    return xQueueCreate(length, itemSize);
}
inline void vQueueDeleteWithCaps(QueueHandle_t queue) { vQueueDelete(queue); }
