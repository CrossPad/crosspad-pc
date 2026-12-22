/** @file test_main.cpp  @brief Catch2, and the tasks its cases left ended after it. */

#include <catch2/catch_session.hpp>

#include "freertos/task.h"

int main(int argc, char* argv[])
{
    const int result = Catch::Session().run(argc, argv);
    vTaskEndScheduler();
    return result;
}
