// AT6558R GNSS power for M6. GNSS_STANDBY selects how it sleeps between idle fixes, decided
// by the t_gnss bench test (docs/hardware.md):
//   false (A): rail off (PIN_3V3_EN low), cold start on every wake
//   true  (B): $PCAS12 standby (CASIC 1.6.9), rail stays on; wake by a UART query
#pragma once

#include <nmea.h>

constexpr bool GNSS_STANDBY = false; // A until t_gnss shows standby + UART wake work

void gnssBegin();        // asleep after this
void gnssWake();
void gnssSleep();
bool gnssAwake();
bool gnssPoll(Fix &out); // drains Serial1 into the parser; true on a new valid fix
