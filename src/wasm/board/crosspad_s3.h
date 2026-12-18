#pragma once
/* The board support header, for the twin: what the firmware's Settings app
 * names from it. There is no STM32 to reset here. */
#ifdef __cplusplus
extern "C" {
#endif
static inline void bsp_stm32_reset(void) {}
#ifdef __cplusplus
}
#endif
