#include "gnss.h"

#include <Arduino.h>

static NmeaParser nmea;
static bool awake = false, uartOn = false, needConfig = false;

// Serial1.end() waits for UART stop events that a never-started UART never sends, so
// begin/end only on a state change.
static void uartBegin()
{
    if (uartOn) return;
    Serial1.begin(9600);
    uartOn = true;
}

static void uartEnd()
{
    if (!uartOn) return;
    Serial1.flush();
    Serial1.end(); // also stops the UART clock (~0.9 mA if left receiving)
    uartOn = false;
}

static void sendPcas(const char *body) // e.g. "PCAS12,65535"
{
    uint8_t cs = 0;
    for (const char *p = body; *p; p++) cs ^= (uint8_t)*p;
    char line[48];
    snprintf(line, sizeof line, "$%s*%02X\r\n", body, cs);
    Serial1.print(line);
}

void gnssBegin()
{
    if (GNSS_STANDBY) { // powered and talking; the first tick decides whether it sleeps
        digitalWrite(PIN_3V3_EN, HIGH);
        uartBegin();
        awake = needConfig = true;
    } else {
        digitalWrite(PIN_3V3_EN, LOW);
        awake = false;
    }
}

void gnssWake()
{
    if (awake) return;
    if (GNSS_STANDBY) {
        uartBegin();
        sendPcas("PCAS06,0"); // any UART traffic; t_gnss checks that it wakes the chip
    } else {
        digitalWrite(PIN_3V3_EN, HIGH);
        uartBegin();
    }
    awake = needConfig = true;
}

void gnssSleep()
{
    if (!awake) return;
    if (GNSS_STANDBY) {
        sendPcas("PCAS12,65535");
        uartEnd();
    } else {
        uartEnd(); // don't feed the unpowered GNSS through its UART pins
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
        char c = (char)Serial1.read();
        if (needConfig) { // it is listening now: only GGA and RMC from here on (less to buffer)
            needConfig = false;
            sendPcas("PCAS03,1,0,0,0,1,0,0,0,0,0,,,0,0");
        }
        if (nmea.feed(c)) {
            out = nmea.fix();
            got = true;
        }
    }
    return got;
}
