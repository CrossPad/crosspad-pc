/**
 * @file    test_main.cpp
 * @brief   Catch2 entry point + FreeRTOS test platform bootstrap.
 *
 * Provides TestPlatform — a reusable helper that sets up FreeRTOS scheduler,
 * FreeRtosEventBus, PcClock, PcLedStrip, NullMidiOutput, and calls
 * crosspad_platform_init(). Each test file includes test_helpers.hpp and
 * calls TestPlatform::init() in a fixture or setup block.
 */

#define CATCH_CONFIG_RUNNER
#include <catch2/catch_session.hpp>

#ifdef _MSC_VER
  #include <Windows.h>
#endif

#include "FreeRTOS.h"
#include "task.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>

// ── FreeRTOS hooks (required by kernel config) ──

extern "C" {

void vApplicationMallocFailedHook(void)
{
    printf("[TEST] Malloc failed!\n");
    for (;;);
}

void vApplicationIdleHook(void)
{
#ifdef _MSC_VER
    Sleep(1);
#endif
}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char* pcTaskName)
{
    printf("[TEST] Stack overflow in task %s\n", pcTaskName);
    for (;;);
}

void vApplicationTickHook(void) {}

} // extern "C"

// ── Run Catch2 inside a FreeRTOS task ──

static std::atomic<int> s_testResult{0};
static int s_argc = 0;
static char** s_argv = nullptr;

static void testRunnerTask(void* pvParameters)
{
    (void)pvParameters;
    s_testResult = Catch::Session().run(s_argc, s_argv);
    /* Not vTaskEndScheduler(): on the POSIX port it deadlocks now and then
     * (2 runs in 1000 under load) with the results already printed, and
     * ctest then reports a passed test as a 1500 s timeout. Nothing is left
     * to tear down that the exit does not. */
    std::fflush(nullptr);
    std::_Exit(s_testResult.load());
}

int main(int argc, char* argv[])
{
    s_argc = argc;
    s_argv = argv;

    if (xTaskCreate(testRunnerTask, "Tests", 16384, NULL, 1, NULL) != pdPASS) {
        printf("[TEST] Failed to create test runner task\n");
        return 1;
    }

#ifndef _WIN32
    // As in the simulator (src/freertos_main.cpp): the port's tick, 1000
    // signals a second, does not break off a system call.
    struct sigaction tick = {};
    if (sigaction(SIGALRM, nullptr, &tick) == 0) {
        tick.sa_flags |= SA_RESTART;
        sigaction(SIGALRM, &tick, nullptr);
    }
#endif
    vTaskStartScheduler();

    return s_testResult.load();
}
