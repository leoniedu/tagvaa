// Test: can the AT6558R sleep between fixes, and how fast is the next fix?
//
// Candidates (docs/hardware.md has the result):
//   - Meshtastic @ 6d41e27 never sends this GNSS a sleep command: the Tag has no
//     PIN_GPS_STANDBY, so it falls back to "hard sleep" = PIN_3V3_EN low (rail off).
//   - AT6558 datasheet 10.6: low power by UART instruction (LNA/antenna off, TCXO on,
//     RTC + RAM kept -> hot start). The ON_OFF pin is not wired to the nRF on this board.
//   - CASIC protocol 1.6.9: "$PCAS12,<stdbysec>*CS" = standby, wakes by itself after
//     stdbysec seconds (max 65535). Documented for the "5L low-power module"; unknown
//     whether this AT6558R firmware accepts it.
//   - Early wake (needed for "strong movement" fixes): unknown; tried here by sending a
//     harmless query ($PCAS06,0) during standby.
//
// Sequence (USB serial, green LED = GNSS sending):
//   1. rail on: time to first fix (cold), then track 120 s
//   2. for 5, 15, 60 min: $PCAS12 standby; did output stop? when did it resume?
//      time from resume to fix; re-track 60 s
//   3. early wake: $PCAS12,600, after 60 s send $PCAS06,0: does output resume?
//   4. rail off 5 min, rail on: time to fix
//   5. decision: standby fixes after 5 and 15 min <= 5 s -> B (standby), else A (rail)
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <battery.h>
#include <dfu_escape.h>
#include <nmea.h>

NmeaParser nmea;
constexpr uint32_t FIX_TIMEOUT_MS = 120000;
constexpr uint32_t COLD_TIMEOUT_MS = 600000; // weak sky (behind a window) needs longer

// Reads GNSS bytes for up to ms. Returns bytes seen. Stops early at the first fix if
// stopAtFix; fixAt gets millis() of that fix (0 if none).
uint32_t pump(uint32_t ms, bool stopAtFix, uint32_t *fixAt = nullptr)
{
    uint32_t n = 0, start = millis();
    if (fixAt) *fixAt = 0;
    while (millis() - start < ms) {
        while (Serial1.available()) {
            n++;
            if (nmea.feed((char)Serial1.read()) && fixAt && *fixAt == 0) {
                *fixAt = millis();
                if (stopAtFix) return n;
            }
        }
        digitalWrite(LED_GREEN, n ? LED_STATE_ON : !LED_STATE_ON);
        dfuEscapePoll();
        delay(5);
    }
    return n;
}

// Waits up to ms for the first GNSS byte; returns millis() of it, or 0.
uint32_t waitFirstByte(uint32_t ms)
{
    uint32_t start = millis();
    while (millis() - start < ms) {
        if (Serial1.available()) return millis();
        digitalWrite(LED_GREEN, !LED_STATE_ON);
        dfuEscapePoll();
        delay(5);
    }
    return 0;
}

void sendPcas(const char *body) // body without '$' and checksum, e.g. "PCAS12,300"
{
    uint8_t cs = 0;
    for (const char *p = body; *p; p++) cs ^= (uint8_t)*p;
    char line[48];
    snprintf(line, sizeof line, "$%s*%02X\r\n", body, cs);
    Serial1.print(line);
    Serial.printf("# sent %s", line);
}

void railOn()
{
    digitalWrite(PIN_3V3_EN, HIGH);
    Serial1.begin(9600);
}

void railOff()
{
    Serial1.end(); // don't feed the unpowered GNSS through its UART pins
    digitalWrite(PIN_3V3_EN, LOW);
}

void printFix(const char *label, float seconds)
{
    const Fix &f = nmea.fix();
    if (seconds < 0) {
        Serial.printf("# ttff %s s=NA\n", label);
    } else {
        Serial.printf("# ttff %s s=%.1f sats=%u hdop=%.1f lat=%.5f lon=%.5f utc=%lu\n", label, seconds, f.sats,
                      f.hdop, f.lat, f.lon, (unsigned long)f.utc_s);
    }
}

// Time from t0 to a fix, in s (or -1).
float fixFrom(uint32_t t0, uint32_t timeoutMs = FIX_TIMEOUT_MS)
{
    uint32_t fixAt;
    pump(timeoutMs, true, &fixAt);
    return fixAt ? (fixAt - t0) / 1000.0f : -1;
}

float standbyRound(uint32_t minutes)
{
    uint32_t sec = minutes * 60;
    char body[24];
    snprintf(body, sizeof body, "PCAS12,%lu", (unsigned long)sec);
    sendPcas(body);
    uint32_t sent = millis();
    pump(2000, false); // the rest of the current NMEA burst and any acknowledgement
    uint32_t after = pump(10000, false);
    Serial.printf("# standby min=%lu bytes_2_to_12s_after=%lu (%s)\n", (unsigned long)minutes, (unsigned long)after,
                  after == 0 ? "asleep" : "still talking");
    if (after != 0) return -1;
    uint32_t woke = waitFirstByte(sec * 1000 + 120000);
    if (!woke) {
        Serial.printf("# standby min=%lu: no wake within %lu s\n", (unsigned long)minutes, (unsigned long)sec + 120);
        return -1;
    }
    Serial.printf("# standby min=%lu woke_after_s=%.1f (expected %lu)\n", (unsigned long)minutes,
                  (woke - sent) / 1000.0f, (unsigned long)sec);
    float s = fixFrom(woke);
    char label[24];
    snprintf(label, sizeof label, "standby_min=%lu", (unsigned long)minutes);
    printFix(label, s);
    pump(60000, false); // re-track
    return s;
}

void setup()
{
    pinMode(LED_GREEN, OUTPUT);
    Serial.begin(115200);
    while (!Serial && millis() < 5000) delay(10);
    Serial.println("# tagvaa t_gnss: AT6558R standby vs rail-off");
    Serial.printf("# battery mv=%u\n", batteryMillivolts());

    // 1. cold start
    railOn();
    uint32_t t0 = millis();
    printFix("cold", fixFrom(t0, COLD_TIMEOUT_MS));
    Serial.printf("# sentences=%lu\n", (unsigned long)nmea.sentences());
    pump(120000, false);

    // 2. timed standby
    float s5 = standbyRound(5);
    float s15 = standbyRound(15);
    standbyRound(60);

    // 3. early wake by UART
    sendPcas("PCAS12,600");
    pump(2000, false);
    uint32_t quiet = pump(58000, false);
    if (quiet == 0) {
        sendPcas("PCAS06,0");
        uint32_t woke = waitFirstByte(10000);
        Serial.printf("# early_wake_by_uart=%s\n", woke ? "yes" : "no");
        if (woke) {
            printFix("early_wake", fixFrom(woke));
        } else {
            railOff(); // cancel the 600 s standby
            delay(2000);
            railOn();
        }
    } else {
        Serial.println("# early_wake_by_uart=NA (did not sleep)");
    }
    pump(60000, false);

    // 4. rail off 5 min
    railOff();
    Serial.println("# rail off 5 min");
    delayPolling(300000);
    railOn();
    printFix("rail_off_min=5", fixFrom(millis()));

    // 5. decision
    bool b = s5 >= 0 && s5 <= 5 && s15 >= 0 && s15 <= 5;
    Serial.printf("# decision=%s\n# done\n", b ? "B (standby)" : "A (rail)");
}

void loop()
{
    pump(1000, false);
}
