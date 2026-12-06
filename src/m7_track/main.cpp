// Milestone 7: team sessions track (spec: docs/superpowers/specs/2026-12-06-team-sessions-design.md,
// plan: docs/superpowers/plans/2026-12-06-m7-track-firmware.md, protocol: docs/tag_protocol.md).
//
// Built from m6_power (modes, GNSS power, stroke rate, CSC cadence for the CS300).
// - A claimed Tag records every outing by itself: Paddling mode is an outing, one track record
//   a second (position, speed, course, fix quality, stroke rate, time of each stroke), sealed
//   with the team key into 512-byte blocks in flash (0x70000-0xED000). Not on USB power, not
//   below 3.40 V. Car or trailer: one point every 30 s.
// - A team phone syncs over the sync GATT service: claim, auth, list, read, confirm, re-key.
// - LoRa off (radio asleep). The button enters the bootloader only with USB connected.
// - Positions never go out on the Nordic UART stream; "# idle_fix" lines go to USB only.
// - USB serial: "status", "factory-reset" (keys and outings erased), "dfu".
#include <Adafruit_TinyUSB.h>
#include <stdarg.h>
#include <Arduino.h>
#include <Wire.h>
#include <acf_tracker.h>
#include <battery.h>
#include <block_store.h>
#include <bluefruit.h>
#include <dfu_escape.h>
#include <key_store.h>
#include <lis2dh.h>
#include <mode_controller.h>
#include <motion_meter.h>
#include <outing_recorder.h>
#include <record_log.h>
#include <stroke_detector.h>
#include <sync_engine.h>
#include <tag_factory_id.h>
#include <track_codec.h>
#include <usb_power.h>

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
constexpr uint32_t LED_BLINK_MS = 30;
constexpr uint32_t LOOP_STALL_MS = 30000;
constexpr uint32_t IDLE_BLINK_MS = 30000;
constexpr uint16_t RECORD_STOP_MV = 3400, SYSTEM_OFF_MV = 3300;
constexpr uint8_t LOW_READINGS = 3;
constexpr uint32_t KEYS_START = 0x6C000, META_START = 0x6E000, BLOCKS_START = 0x70000, BLOCKS_END = 0xED000;
constexpr uint32_t FIX_FRESH_MS = 1500;
constexpr uint16_t FW_VERSION = 0x0701;
constexpr int SYNC_FRAMES_PER_LOOP = 8; // a READ in slices: the FIFO holds 320 ms

// Sync service 5a1d0001-7c4e-4f0b-9b8e-74616776610a and its characteristics, LSB first.
const uint8_t UUID_SYNC[16] = {0x0a, 0x61, 0x76, 0x67, 0x61, 0x74, 0x8e, 0x9b, 0x0b, 0x4f, 0x4e, 0x7c, 0x01, 0x00, 0x1d, 0x5a};
const uint8_t UUID_CONTROL[16] = {0x0a, 0x61, 0x76, 0x67, 0x61, 0x74, 0x8e, 0x9b, 0x0b, 0x4f, 0x4e, 0x7c, 0x02, 0x00, 0x1d, 0x5a};
const uint8_t UUID_DATA[16] = {0x0a, 0x61, 0x76, 0x67, 0x61, 0x74, 0x8e, 0x9b, 0x0b, 0x4f, 0x4e, 0x7c, 0x03, 0x00, 0x1d, 0x5a};

class NrfRng : public Rng
{
  public:
    void fill(uint8_t *p, size_t n) override
    {
        while (n > 0) {
            uint8_t avail = 0;
            sd_rand_application_bytes_available_get(&avail);
            uint8_t k = avail < n ? avail : (uint8_t)n;
            if (k > 0 && sd_rand_application_vector_get(p, k) == NRF_SUCCESS) {
                p += k;
                n -= k;
            } else {
                delay(1);
            }
        }
    }
};

LIS2DH accel;
StrokeDetector detector;
AcfTracker acf;
ModeController ctrl;
MotionMeter motionMeter;
NrfFlashIo flashIo;
NrfRng rng;
KeyStore keyStore(flashIo, KEYS_START);
RecordLog metaLog(flashIo, META_START, BLOCKS_START);
BlockStore store(flashIo, BLOCKS_START, BLOCKS_END, metaLog);
OutingRecorder recorder(store, rng);
SyncEngine *engine = nullptr;

BLEService cscService(UUID16_SVC_CYCLING_SPEED_AND_CADENCE);
BLECharacteristic cscMeasurement(UUID16_CHR_CSC_MEASUREMENT);
BLECharacteristic cscFeature(UUID16_CHR_CSC_FEATURE);
BLECharacteristic sensorLocation(UUID16_CHR_SENSOR_LOCATION);
BLEService syncService(UUID_SYNC);
BLECharacteristic syncControl(UUID_CONTROL);
BLECharacteristic syncData(UUID_DATA);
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
bool lowBattery = false;
uint8_t lowCount = 0, offCount = 0;
Mode advMode = Mode::Paddling; // as set up by setupBle()
uint32_t strokesTotal = 0;

// Stroke events (millis) waiting to be placed in their second of the track.
constexpr uint8_t STROKE_QUEUE = 16;
uint32_t strokeQueue[STROKE_QUEUE];
uint8_t strokeQueueN = 0;
// The track runs two seconds behind: a stroke the tracker reports up to 1 s late still lands
// in its own second. pending[0] is the older second.
TrackSecond pending[2];
uint32_t pendingStartMs[2];
uint8_t pendingN = 0;
uint32_t trackUtc = 0;

// Control writes, copied in the BLE task and handled in loop().
struct ControlWrite {
    uint16_t conn;
    uint16_t len;
    uint8_t data[244];
};
constexpr uint8_t CONTROL_QUEUE = 4;
ControlWrite controlQueue[CONTROL_QUEUE];
volatile uint8_t controlHead = 0, controlTail = 0;
uint16_t sessionConn = BLE_CONN_HANDLE_INVALID;

class BleSyncLink : public SyncLink
{
  public:
    explicit BleSyncLink(uint16_t conn) : conn_(conn) {}
    void indicate(const uint8_t *p, size_t n) override
    {
        if (syncControl.indicateEnabled(conn_)) syncControl.indicate(conn_, p, n);
    }
    bool notifyData(const uint8_t *p, size_t n) override
    {
        return syncData.notifyEnabled(conn_) && syncData.notify(conn_, p, n);
    }
    size_t maxPayload() const override
    {
        BLEConnection *c = Bluefruit.Connection(conn_);
        size_t n = c ? c->getMtu() - 3 : 20;
        return n < 244 ? n : 244; // the characteristics' max length
    }

  private:
    uint16_t conn_;
};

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
    if (conn_hdl == sessionConn) {
        engine->disconnected();
        sessionConn = BLE_CONN_HANDLE_INVALID;
    }
    usbPrintf("# BLE disconnected [%u], reason 0x%02X\n", conn_hdl, reason);
}

void onControlWrite(uint16_t conn_hdl, BLECharacteristic *, uint8_t *data, uint16_t len)
{
    uint8_t next = (controlHead + 1) % CONTROL_QUEUE;
    if (next == controlTail || len == 0 || len > sizeof controlQueue[0].data) return; // full: the phone times out
    ControlWrite &w = controlQueue[controlHead];
    w.conn = conn_hdl;
    w.len = len;
    memcpy(w.data, data, len);
    controlHead = next;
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

    // Open at the link layer: access is proven per session with the team keys.
    syncService.begin();
    syncControl.setProperties(CHR_PROPS_WRITE | CHR_PROPS_INDICATE);
    syncControl.setPermission(SECMODE_OPEN, SECMODE_OPEN);
    syncControl.setMaxLen(244);
    syncControl.setWriteCallback(onControlWrite);
    syncControl.begin();
    syncData.setProperties(CHR_PROPS_NOTIFY);
    syncData.setPermission(SECMODE_OPEN, SECMODE_NO_ACCESS);
    syncData.setMaxLen(244);
    syncData.begin();

    bleuart.begin();

    // iOS scans in the background only for service UUIDs in the advertising packet.
    Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
    Bluefruit.Advertising.addAppearance(APPEARANCE_CADENCE_SENSOR);
    Bluefruit.Advertising.addService(cscService);
    Bluefruit.Advertising.addService(syncService);
    Bluefruit.ScanResponse.addName();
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

void printStatus()
{
    uint64_t rec = recorder.active() ? recorder.outingId() : 0;
    Serial.printf("# status claimed=%d keygen=%lu outings=%d blocks=%lu/%lu lost=%u recording=%08lx%08lx "
                  "mode=%s usb=%d mv=%u low_battery=%d write_failures=%lu\n",
                  keyStore.claimed() ? 1 : 0, (unsigned long)(keyStore.claimed() ? keyStore.keys().keyGen : 0),
                  store.outingCount(), (unsigned long)store.blocksUsed(), (unsigned long)store.blocksTotal(),
                  (unsigned)store.lostOutings(), (unsigned long)(rec >> 32), (unsigned long)(rec & 0xFFFFFFFF),
                  ctrl.mode() == Mode::Paddling ? "paddling" : "idle", usbPowered() ? 1 : 0, lastMv,
                  lowBattery ? 1 : 0, (unsigned long)recorder.writeFailures());
}

void onCommand(const char *line)
{
    if (strcmp(line, "status") == 0) {
        printStatus();
    } else if (strcmp(line, "factory-reset") == 0) {
        recorder.abandon();
        engine->disconnected();
        bool ok = keyStore.erase();
        ok = store.eraseAll() && ok;
        pendingN = 0;
        Serial.println(ok ? "# factory reset done" : "# factory reset FAILED");
    } else {
        Serial.printf("# unknown command \"%s\" (status, factory-reset, dfu)\n", line);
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

    lowCount = lastMv < RECORD_STOP_MV ? lowCount + 1 : 0;
    offCount = lastMv < SYSTEM_OFF_MV ? offCount + 1 : 0;
    lowBattery = lowCount >= LOW_READINGS;
    if (offCount >= LOW_READINGS) {
        recorder.end(EndReason::LowBattery, trackUtc);
        usbPrint("# battery empty: system off (press the button to wake)\n");
        Serial.flush();
        gnssSleep();
        digitalWrite(LED_GREEN, !LED_STATE_ON);
        systemOff(PIN_BUTTON1, LOW);
    }
}

// Places the queued strokes before endMs into the second that started at startMs (a stroke
// reported more than 1 s late goes at its start); later ones stay queued.
void placeStrokes(TrackSecond &s, uint32_t startMs, uint32_t endMs)
{
    uint8_t keep = 0;
    for (uint8_t i = 0; i < strokeQueueN; i++) {
        uint32_t e = strokeQueue[i];
        if ((int32_t)(e - endMs) >= 0) {
            strokeQueue[keep++] = e;
            continue;
        }
        int32_t at = (int32_t)(e - startMs);
        uint32_t off = at <= 0 ? 0 : (uint32_t)at * 256 / 1000;
        if (s.strokes < 3) s.strokeAt[s.strokes++] = off > 255 ? 255 : (uint8_t)off;
    }
    strokeQueueN = keep;
}

// Fix and rate as seen at the start of the second; the strokes come later (placeStrokes).
TrackSecond beginSecond(uint32_t now)
{
    uint32_t gpsUtc = utcNow(now);
    if (trackUtc == 0 || gpsUtc == 0) trackUtc = gpsUtc;
    else if (++trackUtc + 2 < gpsUtc || gpsUtc + 2 < trackUtc) trackUtc = gpsUtc; // 1 s steps unless it drifts
    TrackSecond s;
    s.utc_s = trackUtc;
    s.fix = haveFix && now - lastFixMs < FIX_FRESH_MS;
    if (s.fix) {
        s.lat = lastFix.lat;
        s.lon = lastFix.lon;
        s.speed_ms = lastFix.speed_ms;
        s.course_deg = lastFix.course_deg;
        s.hdop = lastFix.hdop;
        s.sats = lastFix.sats;
    }
    s.rateValid = acf.valid();
    s.rate = acf.rate();
    return s;
}

// Starts, feeds and ends outings: one per Paddling stretch, on a claimed Tag, on battery.
void trackSecond(uint32_t now, Mode m)
{
    bool keysChanged = engine->keysChanged();
    if (recorder.active()) {
        if (keysChanged && !keyStore.claimed()) recorder.abandon(); // released: the store was erased
        else if (keysChanged) recorder.end(EndReason::KeyChange, trackUtc);
        else if (m == Mode::Idle) recorder.end(EndReason::Quiet, trackUtc);
        else if (usbPowered()) recorder.end(EndReason::UsbPower, trackUtc);
        else if (lowBattery) recorder.end(EndReason::LowBattery, trackUtc);
        else if (pendingN == 2) {
            placeStrokes(pending[0], pendingStartMs[0], pendingStartMs[1]);
            recorder.second(pending[0]);
            pending[0] = pending[1];
            pendingStartMs[0] = pendingStartMs[1];
            pendingN = 1;
        }
        if (!recorder.active()) usbPrint("# outing end\n");
    }
    bool canRecord = m == Mode::Paddling && keyStore.claimed() && !usbPowered() && !lowBattery &&
                     lastMv >= RECORD_STOP_MV;
    if (!recorder.active() && canRecord) {
        recorder.start(keyStore.keys());
        pendingN = 0;
        strokeQueueN = 0;
        usbPrintf("# outing start keygen=%lu\n", (unsigned long)keyStore.keys().keyGen);
    }
    if (!recorder.active()) {
        pendingN = 0;
        strokeQueueN = 0;
        return;
    }
    pending[pendingN] = beginSecond(now);
    pendingStartMs[pendingN] = now;
    pendingN++;
}

// Once per second: modes, GNSS power, the track.
void everySecond(uint32_t now)
{
    secs++;
    ctrl.tick(now, acf.valid());
    Mode m = ctrl.mode();

    bool want = ctrl.gnssWanted();
    if (want && !gnssAwake()) gnssWake();
    if (!want && gnssAwake()) gnssSleep();

    IdleFixResult r;
    if (ctrl.idleFixEnded(r)) {
        if (r.ok) {
            usbPrintf("# idle_fix t_ms=%lu ok=1 ttff_s=%.1f movement=%d lat=%.6f lon=%.6f sats=%u hdop=%.1f "
                      "speed=%.2f anchor_m=%.0f mode=%s\n",
                      (unsigned long)now, r.ttffMs / 1000.0f, r.movement ? 1 : 0, lastFix.lat, lastFix.lon,
                      (unsigned)lastFix.sats, lastFix.hdop, lastFix.speed_ms, ctrl.anchorDistanceM(lastFix),
                      ctrl.mode() == Mode::Paddling ? "paddling" : "idle");
        } else {
            usbPrintf("# idle_fix t_ms=%lu ok=0 ttff_s=%.1f movement=%d\n", (unsigned long)now, r.ttffMs / 1000.0f,
                      r.movement ? 1 : 0);
        }
    }
    setAdvertising(m);
    trackSecond(now, m);

    static uint32_t lastIdleBlink = 0;
    if (m == Mode::Idle && now - lastIdleBlink >= IDLE_BLINK_MS) {
        lastIdleBlink = now;
        blink(now);
    }
}

void handleSync()
{
    while (controlTail != controlHead) {
        ControlWrite &w = controlQueue[controlTail];
        if (w.conn != sessionConn) { // one session: a new phone starts over
            engine->disconnected();
            sessionConn = w.conn;
        }
        BleSyncLink link(w.conn);
        BudgetLink budget(link, SYNC_FRAMES_PER_LOOP);
        engine->command(w.data, w.len, budget);
        controlTail = (controlTail + 1) % CONTROL_QUEUE;
    }
    if (sessionConn != BLE_CONN_HANDLE_INVALID) {
        BleSyncLink link(sessionConn);
        BudgetLink budget(link, SYNC_FRAMES_PER_LOOP);
        engine->pump(budget);
    }
}

void setup()
{
    pinMode(LED_GREEN, OUTPUT);
    digitalWrite(PIN_3V3_EN, LOW);
    dfuButtonNeedsUsb() = true; // a long press on the water must not stop recording

    Serial.begin(115200);
    while (!Serial && millis() < 2000) delay(10);
    Serial.println("# tagvaa: milestone 7 (team sessions track)");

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
    static SyncEngine syncEngine(keyStore, store, rng, factoryId, FW_VERSION);
    engine = &syncEngine;
    Serial.printf("# radio %s (asleep, LoRa off)\n", radioBegin() ? "ok" : "FAILED");
    gnssBegin();

    lastMv = batteryMillivolts();
    keyStore.begin();
    metaLog.begin();
    store.begin();
    setSerialCommandHandler(onCommand);
    Serial.printf("# advertising as \"%s\"\n# name %s addr %s\n", tagName, tagName, tagAddr);
    printStatus();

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
                     "# tagvaa 7 (track), 100 Hz, +-4 g, uptime %lu ms\n# id name=%s addr=%s\n# battery t_ms=%lu mv=%u\n"
                     "# m7 status run_s=%lu mv=%u mode=%s strokes=%lu fixes_ok=%lu fixes_failed=%lu claimed=%d "
                     "outings=%d recording=%d\n"
                     "seq,t_ms,x_mg,y_mg,z_mg\n",
                     (unsigned long)now, tagName, tagAddr, (unsigned long)now, lastMv, (unsigned long)secs, lastMv,
                     ctrl.mode() == Mode::Paddling ? "paddling" : "idle", (unsigned long)strokesTotal,
                     (unsigned long)st.fixesOk, (unsigned long)st.fixesFailed, keyStore.claimed() ? 1 : 0,
                     store.outingCount(), recorder.active() ? 1 : 0);
            bleSend(h, hdr, strlen(hdr));
        } else if (!want) {
            streaming[h] = false;
        }
    }

    // Drain the FIFO: motion level, stroke tracker; raw lines only to BLE subscribers.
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
        if (motionMeter.update(s.x_mg, s.y_mg, s.z_mg)) ctrl.motion(now, motionMeter.stdMg());
        detector.update(s.x_mg / 1000.0f, s.y_mg / 1000.0f, s.z_mg / 1000.0f);
        if (detector.samples() >= 500 && acf.update(detector.signal(), detector.samples())) {
            double ago = (double)detector.samples() - acf.eventSample();
            uint32_t eventMs = t - (uint32_t)(ago * SAMPLE_PERIOD_MS + 0.5);
            crankRevs++;
            lastCrankEventTime = (uint16_t)(((uint64_t)eventMs * 1024) / 1000);
            strokesTotal++;
            if (strokeQueueN < STROKE_QUEUE) strokeQueue[strokeQueueN++] = eventMs;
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
        if (now - lastSecond >= 1000) lastSecond = now; // fell behind (flash erase): resync
        everySecond(now);
    }

    handleSync();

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
    bool active = ctrl.mode() == Mode::Paddling || gnssAwake() || sessionConn != BLE_CONN_HANDLE_INVALID;
    delayPolling(active ? POLL_ACTIVE_MS : POLL_IDLE_MS);
}
