// True while USB (VBUS) powers the Tag: charging, or on the bench.
#pragma once

#include <Arduino.h>
#include <nrf_sdm.h>
#include <nrf_soc.h>

inline bool usbPowered()
{
    uint8_t sd = 0;
    sd_softdevice_is_enabled(&sd);
    uint32_t status = 0;
    if (sd) sd_power_usbregstatus_get(&status);
    else status = NRF_POWER->USBREGSTATUS;
    return status & POWER_USBREGSTATUS_VBUSDETECT_Msk;
}
