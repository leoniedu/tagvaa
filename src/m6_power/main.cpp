// Milestone 6: power management (spec: docs/superpowers/specs/2026-11-23-m6-power-battery-test-design.md).
//
// Built from m5_acf (LIS2DH 100 Hz -> StrokeDetector -> AcfTracker -> CSC cadence for the CS300).
// - Paddling (rate for 10 s, or an idle fix outside the 200 m anchor circle): GNSS on,
//   LoRa status packet every 15 s, fast advertising, green blink per stroke.
// - Idle (no rate and no speed for 3 min): GNSS asleep, one fix every 15 min with back-off,
//   an immediate fix on strong movement, one LoRa packet per idle fix, slow advertising,
//   green blink every 30 s.
// - Log: one 32-byte record per 10 min (paddling) / 60 min (idle) window in raw flash
//   0xD0000-0xED000. USB serial: "dump" (CSV), "clear" (new run), "dfu".
// - Below 3.40 V: last record, logging stops. Below 3.30 V: system off (button wakes).
#include <Adafruit_TinyUSB.h>
#include <stdarg.h>
#include <Arduino.h>
#include <Wire.h>
#include <acf_tracker.h>
#include <battery.h>
#include <bluefruit.h>
#include <dfu_escape.h>
#include <lis2dh.h>
#include <lora_packet.h>
#include <mode_controller.h>
#include <motion_meter.h>
#include <power_log.h>
#include <record_log.h>
#include <stroke_detector.h>
#include <tag_factory_id.h>

#include "flash_io_nrf.h"
#include "gnss.h"
#include "radio.h"

static char tagName[32];
static char tagAddr[24];

constexpr uint16_t APPEARANCE_CADENCE_SENSOR = 0x0483;
constexpr uint8_t CSC_FLAG_CRANK_DATA = 0x02;
constexpr uint16_t CSC_FEATURE_CRANK = 0x0002;
constexpr uint8_t SENSOR_LOCATION_OTHER = 0x00;
constexpr uint8_t MAX_CONNECTIONS = 2;
constexpr uint32_t SAMPLE_PERIOD_MS = 10;
constexpr uint32_t POLL_ACTIVE_MS = 50, POLL_IDLE_MS = 250; // FIFO holds 320 ms at 100 Hz
constexpr uint32_t CSC_EVERY_MS = 1000;
constexpr uint32_t BATTERY_EVERY_MS = 60000;
constexpr uint32_t LORA_EVERY_MS = 15000;
constexpr uint32_t LED_BLINK_MS = 30;
constexpr uint32_t LOOP_STALL_MS = 30000;
constexpr uint32_t IDLE_BLINK_MS = 30000;
constexpr uint16_t LOG_STOP_MV = 3400, SYSTEM_OFF_MV = 3300;
constexpr uint8_t LOW_READINGS = 3;
constexpr uint32_t LOG_START = 0xD0000, LOG_END = 0xED000;
constexpr uint32_t FIX_FRESH_MS = 60000;

LIS2DH accel;
StrokeDetector detector;
AcfTracker acf;
ModeController ctrl;
MotionMeter motionMeter;
WindowAccumulator acc;
NrfFlashIo flashIo;
RecordLog plog(flashIo, LOG_START, LOG_END);

BLEService cscService(UUID16_SVC_CYCLING_SPEED_AND_CADENCE);
BLECharacteristic cscMeasurement(UUID16_CHR_CSC_MEASUREMENT);
BLECharacteristic cscFeature(UUID16_CHR_CSC_FEATURE);
BLECharacteristic sensorLocation(UUID16_CHR_SENSOR_LOCATION);
BLEUart bleuart;
BLEDis deviceInfo;
BLEBas battery;

uint16_t crankRevs = 0;
uint16_t lastCrankEventTime = 0;
bool streaming[MAX_CONNECTIONS] = {false};
uint32_t ledOffAt = 0;

uint8_t factoryId[6];
Fix lastFix;
bool haveFix = false;
uint32_t lastFixMs = 0;
uint32_t secs = 0; // seconds since boot (own counter: millis() wraps after 49.7 days)
uint16_t lastMv = 0;
bool logging = true;
uint8_t lowCount = 0, offCount = 0;
Mode advMode = Mode::Paddling; // as set up by setupBle()
uint32_t lastLoraMs = 0, loraSent = 0;
uint32_t strokesTotal = 0, paddleStrokesTotal = 0, paddleAnchorTotal = 0;

uint8_t batteryPercent(uint16_t mv)
{
    static const uint16_t ocv[] = {4160, 4020, 3940, 3870, 3810, 3760, 3740, 3720, 3680, 3620, 2990};
    if (mv >= ocv[0]) return 100;
    for (int i = 1; i < 11; i++) {
        if (mv >= ocv[i]) {
            return (uint8_t)(100 - 10 * i + 10 * (mv - ocv[i]) / (ocv[i - 1] - ocv[i]));
        }
    }
    return 0;
}

uint8_t connectionCount()
{
    uint8_t n = 0;
    for (uint16_t h = 0; h < MAX_CONNECTIONS; h++) n += Bluefruit.connected(h);
    return n;
}

bool anyStreaming()
{
    for (uint16_t h = 0; h < MAX_CONNECTIONS; h++) {
        if (streaming[h]) return true;
    }
    return false;
}

// Serial.print loops while the host holds the port open without reading (2026-12-05 hang):
// periodic lines are dropped instead when the 256-byte USB buffer has no room.
void usbPrint(const char *text)
{
    size_t n = strlen(text);
    if (Serial && (size_t)Serial.availableForWrite() >= n) Serial.write(text, n);
}

void usbPrintf(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    usbPrint(line);
}

// Loop guard: if loop() stops running for LOOP_STALL_MS (blocked I/O), restart. A software
// timer, not the hardware watchdog, which survives a soft reset into the UF2 bootloader.
volatile uint32_t loopAliveMs = 0;
SoftwareTimer loopGuard;

void loopGuardCheck(TimerHandle_t)
{
    if (millis() - loopAliveMs > LOOP_STALL_MS) NVIC_SystemReset();
}

void onConnect(uint16_t conn_hdl)
{
    BLEConnection *conn = Bluefruit.Connection(conn_hdl);
    char peer[32] = {0};
    conn->getPeerName(peer, sizeof peer);
    usbPrintf("# BLE connected [%u] %s, interval %u x 1.25 ms\n", conn_hdl, peer, conn->getConnectionInterval());
    if (connectionCount() < MAX_CONNECTIONS) Bluefruit.Advertising.start(0);
}

void onDisconnect(uint16_t conn_hdl, uint8_t reason)
{
    if (conn_hdl < MAX_CONNECTIONS) streaming[conn_hdl] = false;
    usbPrintf("# BLE disconnected [%u], reason 0x%02X\n", conn_hdl, reason);
}

// A single notify is cut at the characteristic's 247 bytes: send longer text in pieces.
void bleSend(uint16_t h, const char *p, size_t n)
{
    while (n > 0) {
        size_t k = n < 240 ? n : 240;
        if (bleuart.write(h, (const uint8_t *)p, k) == 0) return; // no free buffer: drop the rest
        p += k;
        n -= k;
    }
}

void output(const char *text)
{
    for (uint16_t h = 0; h < MAX_CONNECTIONS; h++) {
        if (streaming[h]) bleSend(h, text, strlen(text));
    }
    usbPrint(text);
}

void notifyCsc()
{
    uint8_t data[5] = {
        CSC_FLAG_CRANK_DATA,
        (uint8_t)(crankRevs & 0xFF),
        (uint8_t)(crankRevs >> 8),
        (uint8_t)(lastCrankEventTime & 0xFF),
        (uint8_t)(lastCrankEventTime >> 8),
    };
    for (uint16_t h = 0; h < MAX_CONNECTIONS; h++) {
        if (Bluefruit.connected(h) && cscMeasurement.notifyEnabled(h)) cscMeasurement.notify(h, data, sizeof data);
    }
}

void setupBle()
{
    Bluefruit.configPrphBandwidth(BANDWIDTH_MAX);
    Bluefruit.begin(MAX_CONNECTIONS, 0);
    tag_apply_name("tagvaa", tagName, sizeof tagName, tagAddr, sizeof tagAddr);
    Bluefruit.setAppearance(APPEARANCE_CADENCE_SENSOR);
    Bluefruit.setTxPower(4);
    Bluefruit.autoConnLed(false);
    Bluefruit.Periph.setConnectCallback(onConnect);
    Bluefruit.Periph.setDisconnectCallback(onDisconnect);

    deviceInfo.setManufacturer("DIY");
    deviceInfo.setModel("tagvaa (WisMesh Tag)");
    deviceInfo.begin();
    battery.begin();
    battery.write(batteryPercent(batteryMillivolts()));

    cscService.begin();
    cscMeasurement.setProperties(CHR_PROPS_NOTIFY);
    cscMeasurement.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
    cscMeasurement.setMaxLen(5);
    cscMeasurement.begin();
    cscFeature.setProperties(CHR_PROPS_READ);
    cscFeature.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
    cscFeature.setFixedLen(2);
    cscFeature.begin();
    cscFeature.write16(CSC_FEATURE_CRANK);
    sensorLocation.setProperties(CHR_PROPS_READ);
    sensorLocation.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
    sensorLocation.setFixedLen(1);
    sensorLocation.begin();
    sensorLocation.write8(SENSOR_LOCATION_OTHER);

    bleuart.begin();

    Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
    Bluefruit.Advertising.addAppearance(APPEARANCE_CADENCE_SENSOR);
    Bluefruit.Advertising.addService(cscService);
    Bluefruit.Advertising.addName();
    Bluefruit.ScanResponse.addService(bleuart);
    Bluefruit.Advertising.restartOnDisconnect(true);
    Bluefruit.Advertising.setInterval(32, 244);
    Bluefruit.Advertising.setFastTimeout(30);
    Bluefruit.Advertising.start(0);
}

// Fast advertising while paddling (the CS300 reconnects quickly), ~1.28 s while idle.
void setAdvertising(Mode m)
{
    if (m == advMode) return;
    advMode = m;
    Bluefruit.Advertising.stop();
    if (m == Mode::Paddling) {
        Bluefruit.Advertising.setInterval(32, 244);
        Bluefruit.Advertising.setFastTimeout(30);
    } else {
        Bluefruit.Advertising.setInterval(2048, 2048);
        Bluefruit.Advertising.setFastTimeout(0);
    }
    if (connectionCount() < MAX_CONNECTIONS) Bluefruit.Advertising.start(0);
}

uint32_t utcNow(uint32_t now)
{
    return haveFix ? lastFix.utc_s + (now - lastFixMs) / 1000 : 0;
}

void appendRecord(const Record &r)
{
    if (logging && !plog.append((const uint8_t *)&r)) {
        usbPrintf("# log append failed: records=%lu write_failures=%lu\n", (unsigned long)plog.count(),
                  (unsigned long)plog.writeFailures());
    }
}

void sendLora(uint32_t now)
{
    uint8_t p[LORA_PACKET_SIZE];
    bool fresh = haveFix && now - lastFixMs < FIX_FRESH_MS;
    encodePacket(p, factoryId, ctrl.mode(), ctrl.trigger(), fresh, lastFix, acf.rate(), acf.valid(), lastMv);
    bool ok = radioSend(p, sizeof p);
    lastLoraMs = now;
    loraSent++;
    acc.addLoraPacket();
    usbPrintf("# lora n=%lu ok=%d\n", (unsigned long)loraSent, ok);
}

void onCommand(const char *line)
{
    if (strcmp(line, "dump") == 0) {
        Serial.println(CSV_HEADER);
        uint8_t raw[RECORD_SIZE];
        char csv[200];
        for (uint32_t i = 0; i < plog.count(); i++) {
            if (!plog.read(i, raw)) break;
            Record r;
            memcpy(&r, raw, sizeof r);
            formatCsv(r, plog.isTorn(i), csv, sizeof csv);
            Serial.print(csv); // blocking: the host asked for it (the guard ends a stalled dump)
            if (i % 16 == 15) Serial.flush();
            loopAliveMs = millis();
        }
        Serial.printf("# dump end, %lu records\n", (unsigned long)plog.count());
    } else if (strcmp(line, "clear") == 0) {
        bool ok = plog.clear();
        logging = true; // a new run: also after low_battery (charging does not reboot)
        lowCount = offCount = 0;
        acc = WindowAccumulator();
        appendRecord(makeEvent(REC_CLEAR, secs, utcNow(millis()), lastMv));
        if (ok) Serial.println("# cleared");
        else Serial.printf("# clear FAILED: %lu records remain\n", (unsigned long)plog.count());
    } else {
        Serial.printf("# unknown command \"%s\" (dump, clear, dfu)\n", line);
    }
}

void blink(uint32_t now)
{
    digitalWrite(LED_GREEN, LED_STATE_ON);
    ledOffAt = now + LED_BLINK_MS;
}

void checkBattery(uint32_t now)
{
    lastMv = batteryMillivolts();
    battery.write(batteryPercent(lastMv));
    char msg[48];
    snprintf(msg, sizeof msg, "# battery t_ms=%lu mv=%u\n", (unsigned long)now, lastMv);
    output(msg);

    lowCount = lastMv < LOG_STOP_MV ? lowCount + 1 : 0;
    offCount = lastMv < SYSTEM_OFF_MV ? offCount + 1 : 0;
    if (logging && lowCount >= LOW_READINGS) {
        appendRecord(acc.close(secs, utcNow(now), lastMv));
        appendRecord(makeEvent(REC_LOW_BATTERY, secs, utcNow(now), lastMv));
        logging = false;
    }
    if (offCount >= LOW_READINGS) {
        usbPrint("# battery empty: system off (press the button to wake)\n");
        Serial.flush();
        gnssSleep();
        digitalWrite(LED_GREEN, !LED_STATE_ON);
        systemOff(PIN_BUTTON1, LOW);
    }
}

// Once per second: modes, GNSS power, LoRa, log window.
void everySecond(uint32_t now)
{
    secs++;
    ctrl.tick(now, acf.valid());
    Mode m = ctrl.mode();
    acc.second(m, ctrl.trigger(), gnssAwake());
    if (m == Mode::Paddling) {
        if (ctrl.trigger() == Trigger::Anchor) paddleAnchorTotal++;
        else paddleStrokesTotal++;
    }

    bool want = ctrl.gnssWanted();
    if (want && !gnssAwake()) gnssWake();
    if (!want && gnssAwake()) gnssSleep();

    IdleFixResult r;
    if (ctrl.idleFixEnded(r)) {
        acc.idleFix(r);
        char msg[192];
        if (r.ok) {
            snprintf(msg, sizeof msg,
                     "# idle_fix t_ms=%lu ok=1 ttff_s=%.1f movement=%d lat=%.6f lon=%.6f sats=%u hdop=%.1f "
                     "speed=%.2f anchor_m=%.0f mode=%s\n",
                     (unsigned long)now, r.ttffMs / 1000.0f, r.movement ? 1 : 0, lastFix.lat, lastFix.lon,
                     (unsigned)lastFix.sats, lastFix.hdop, lastFix.speed_ms, ctrl.anchorDistanceM(lastFix),
                     ctrl.mode() == Mode::Paddling ? "paddling" : "idle");
        } else {
            snprintf(msg, sizeof msg, "# idle_fix t_ms=%lu ok=0 ttff_s=%.1f movement=%d\n", (unsigned long)now,
                     r.ttffMs / 1000.0f, r.movement ? 1 : 0);
        }
        output(msg);
        sendLora(now);
    }
    if (m == Mode::Paddling && now - lastLoraMs >= LORA_EVERY_MS) sendLora(now);
    setAdvertising(m);

    if (acc.due()) appendRecord(acc.close(secs, utcNow(now), lastMv));

    static uint32_t lastIdleBlink = 0;
    if (m == Mode::Idle && now - lastIdleBlink >= IDLE_BLINK_MS) {
        lastIdleBlink = now;
        blink(now);
    }
}

void setup()
{
    pinMode(LED_GREEN, OUTPUT);
    digitalWrite(PIN_3V3_EN, LOW);

    Serial.begin(115200);
    while (!Serial && millis() < 2000) delay(10);
    Serial.println("# tagvaa: milestone 6 (power management, LoRa, flash log)");

    Wire.begin();
    Wire.setClock(400000);
    if (!accel.begin(Wire)) {
        while (true) {
            Serial.println("# ERROR: LIS2DH not found");
            digitalToggle(LED_GREEN);
            delayPolling(100);
        }
    }
    accel.configure(LIS2DH::ODR_100HZ, true);
    setupBle();
    tag_factory_id(factoryId);
    Serial.printf("# radio %s\n", radioBegin() ? "ok" : "FAILED");
    gnssBegin();
    Serial.printf("# gnss sleep by %s\n", GNSS_STANDBY ? "standby ($PCAS12)" : "rail off");

    lastMv = batteryMillivolts();
    plog.begin();
    appendRecord(makeEvent(REC_BOOT, 0, 0, lastMv));
    setSerialCommandHandler(onCommand);
    Serial.printf("# advertising as \"%s\"\n# name %s addr %s\n# log %lu records\n", tagName, tagName, tagAddr,
                  (unsigned long)plog.count());

    loopAliveMs = millis();
    loopGuard.begin(5000, loopGuardCheck);
    loopGuard.start();
}

void loop()
{
    uint32_t now = millis();
    loopAliveMs = now;

    for (uint16_t h = 0; h < MAX_CONNECTIONS; h++) {
        bool want = Bluefruit.connected(h) && bleuart.notifyEnabled(h);
        if (want && !streaming[h]) {
            streaming[h] = true;
            const ModeStats &st = ctrl.stats();
            char hdr[400];
            snprintf(hdr, sizeof hdr,
                     "# tagvaa 6 (power), 100 Hz, +-4 g, uptime %lu ms\n# id name=%s addr=%s\n# battery t_ms=%lu mv=%u\n"
                     "# m6 status run_s=%lu mv=%u mode=%s strokes=%lu paddle_strokes_s=%lu paddle_anchor_s=%lu "
                     "fixes_ok=%lu fixes_failed=%lu log_records=%lu log_failures=%lu logging=%d\n"
                     "seq,t_ms,x_mg,y_mg,z_mg\n",
                     (unsigned long)now, tagName, tagAddr, (unsigned long)now, lastMv, (unsigned long)secs, lastMv,
                     ctrl.mode() == Mode::Paddling ? "paddling" : "idle", (unsigned long)strokesTotal,
                     (unsigned long)paddleStrokesTotal, (unsigned long)paddleAnchorTotal,
                     (unsigned long)st.fixesOk, (unsigned long)st.fixesFailed, (unsigned long)plog.count(),
                     (unsigned long)plog.writeFailures(), logging ? 1 : 0);
            bleSend(h, hdr, strlen(hdr));
        } else if (!want) {
            streaming[h] = false;
        }
    }

    // Drain the FIFO: motion level, stroke tracker; raw lines only to BLE subscribers (on USB
    // they would bury the "dump" output).
    bool rawListeners = anyStreaming();
    bool listening = rawListeners || Serial;
    bool overrun = false;
    uint8_t n = accel.fifoCount(&overrun);
    if (overrun && listening) {
        char msg[48];
        snprintf(msg, sizeof msg, "# FIFO overrun before seq %lu\n", (unsigned long)detector.samples());
        output(msg);
    }
    static char buf[32 * 40 + 64];
    size_t len = 0;
    for (uint8_t i = 0; i < n; i++) {
        AccelSample s;
        if (!accel.read(s)) break;
        uint32_t t = now - (uint32_t)(n - 1 - i) * SAMPLE_PERIOD_MS;
        if (rawListeners) {
            len += snprintf(buf + len, sizeof buf - len, "%lu,%lu,%d,%d,%d\n", (unsigned long)detector.samples(),
                            (unsigned long)t, s.x_mg, s.y_mg, s.z_mg);
        }
        if (motionMeter.update(s.x_mg, s.y_mg, s.z_mg)) {
            ctrl.motion(now, motionMeter.stdMg());
            acc.motion(motionMeter.stdMg());
        }
        detector.update(s.x_mg / 1000.0f, s.y_mg / 1000.0f, s.z_mg / 1000.0f);
        if (detector.samples() >= 500 && acf.update(detector.signal(), detector.samples())) {
            double ago = (double)detector.samples() - acf.eventSample();
            uint32_t eventMs = t - (uint32_t)(ago * SAMPLE_PERIOD_MS + 0.5);
            crankRevs++;
            lastCrankEventTime = (uint16_t)(((uint64_t)eventMs * 1024) / 1000);
            strokesTotal++;
            acc.addStrokes(1);
            if (rawListeners) {
                len += snprintf(buf + len, sizeof buf - len, "# acf n=%lu t_ms=%lu\n", (unsigned long)acf.events(),
                                (unsigned long)eventMs);
            }
            if (ctrl.mode() == Mode::Paddling) blink(now);
        }
    }
    if (len > 0) {
        for (uint16_t h = 0; h < MAX_CONNECTIONS; h++) {
            if (streaming[h]) bleSend(h, buf, len);
        }
    }

    Fix f;
    if (gnssPoll(f)) {
        lastFix = f;
        haveFix = true;
        lastFixMs = now;
        ctrl.fix(now, f);
    }

    static uint32_t lastSecond = 0;
    if (now - lastSecond >= 1000) {
        lastSecond += 1000;
        if (now - lastSecond >= 1000) lastSecond = now; // fell behind (flash erase, radio): resync
        everySecond(now);
    }

    static uint32_t lastCsc = 0;
    if (now - lastCsc >= CSC_EVERY_MS) {
        lastCsc = now;
        notifyCsc();
        if (listening) {
            char msg[96];
            snprintf(msg, sizeof msg, "# rate t_ms=%lu acf=%.1f valid=%d revs=%u mode=%s\n", (unsigned long)now,
                     acf.rate(), acf.valid() ? 1 : 0, (unsigned)crankRevs,
                     ctrl.mode() == Mode::Paddling ? "paddling" : "idle");
            output(msg);
        }
    }

    static uint32_t lastBattery = 0;
    if (now - lastBattery >= BATTERY_EVERY_MS) {
        lastBattery = now;
        checkBattery(now);
    }

    if (ledOffAt && (int32_t)(now - ledOffAt) >= 0) {
        digitalWrite(LED_GREEN, !LED_STATE_ON);
        ledOffAt = 0;
    }
    bool active = ctrl.mode() == Mode::Paddling || gnssAwake() || rawListeners;
    delayPolling(active ? POLL_ACTIVE_MS : POLL_IDLE_MS);
}
