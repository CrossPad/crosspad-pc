#pragma once
/* The BSP's bsp_sdmmc.h, for the twin: the page's /sdcard is always there, so
 * the Firmware app's "no card inserted" check (fw_view_service.cpp) sees a
 * card. */
struct sdmmc_card_t;
inline sdmmc_card_t *bsp_sdcard_get_handle(void)
{
    static char card;
    return reinterpret_cast<sdmmc_card_t *>(&card);
}
