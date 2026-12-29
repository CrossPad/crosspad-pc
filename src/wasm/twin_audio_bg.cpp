/**
 * @file    twin_audio_bg.cpp
 * @brief   The board's streaming task (audio_bg) for an app with an engine of
 *          its own (Beat Flow): its pass every few milliseconds, its reads off
 *          the browser's card.
 */
#include "FreeRTOS.h"
#include "task.h"

#include <atomic>
#include <cstdint>
#include <cstdio>

namespace {

std::atomic<void (*)()> s_pass{nullptr};

void streamTask(void*)
{
    for (;;) {
        if (auto* pass = s_pass.load(std::memory_order_acquire)) pass();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

} // namespace

extern "C" void audio_bg_set_pass(void (*pass)(void))
{
    s_pass.store(pass, std::memory_order_release);
    static bool started = false;
    if (!started) started = xTaskCreate(streamTask, "audio_bg", 4096, nullptr, 5, nullptr) == pdPASS;
}

/// A page has no render deadline to miss.
extern "C" void audio_rt_set_overload_hook(void (*)(bool over)) {}

extern "C" uint32_t sample_port_pread(const char* path, uint32_t offset, void* dst, uint32_t bytes)
{
    std::FILE* f = path && dst ? std::fopen(path, "rb") : nullptr;
    if (!f) return 0;
    const size_t got = std::fseek(f, (long)offset, SEEK_SET) == 0 ? std::fread(dst, 1, bytes, f) : 0;
    std::fclose(f);
    return (uint32_t)got;
}

/// Nothing stays open between reads.
void sample_player_port_forget_dir(const char*) {}
