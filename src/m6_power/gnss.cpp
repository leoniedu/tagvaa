#include "gnss.h"

#include <Arduino.h>

static NmeaParser nmea;
static bool awake = false;

static void sendPcas(const char *body) // e.g. "PCAS12,65535"
{
    uint8_t cs = 0;
    for (const char *p = body; *p; p++) cs ^= (uint8_t)*p;
    char line[32];
    snprintf(line, sizeof line, "$%s*%02X\r\n", body, cs);
    Serial1.print(line);
}

void gnssBegin()
{
    if (GNSS_STANDBY) {
        digitalWrite(PIN_3V3_EN, HIGH);
        Serial1.begin(9600);
        awake = true;
    }
    gnssSleep();
}

void gnssWake()
{
    if (GNSS_STANDBY) {
        sendPcas("PCAS06,0"); // any UART traffic; t_gnss checks that it wakes the chip
    } else {
        digitalWrite(PIN_3V3_EN, HIGH);
        Serial1.begin(9600);
    }
    awake = true;
}

void gnssSleep()
{
    if (GNSS_STANDBY) {
        sendPcas("PCAS12,65535");
    } else {
        Serial1.end(); // don't feed the unpowered GNSS through its UART pins
        digitalWrite(PIN_3V3_EN, LOW);
    }
    awake = false;
}

bool gnssAwake() { return awake; }

bool gnssPoll(Fix &out)
{
    if (!awake) return false;
    bool got = false;
    while (Serial1.available()) {
        if (nmea.feed((char)Serial1.read())) {
            out = nmea.fix();
            got = true;
        }
    }
    return got;
}
