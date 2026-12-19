#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <esp_system.h>
#include <time.h>

#include "GpsRmcParser.h"

#if defined(__has_include)
  #if __has_include("secrets.h")
    #include "secrets.h"
  #else
    #include "secrets.example.h"
  #endif
#else
  #include "secrets.example.h"
#endif

namespace {
constexpr uint8_t RF_DATA_PIN = 27;
constexpr int GPS_RX_PIN = 16;
constexpr int GPS_TX_PIN = 17;
constexpr size_t GPS_LINE_CAPACITY = 128;
constexpr size_t PENDING_EVENT_CAPACITY = 8;
constexpr uint32_t GPS_FIX_TIMEOUT_MS = 15000;
constexpr uint32_t HEARTBEAT_INTERVAL_MS = 10000;
constexpr uint32_t WIFI_RETRY_INTERVAL_MS = 15000;
constexpr uint32_t HTTP_RETRY_INTERVAL_MS = 5000;
constexpr uint32_t TIME_SYNC_RETRY_INTERVAL_MS = 60000;
constexpr time_t MIN_VALID_TLS_TIME = 1704067200;
constexpr uint32_t RF_DEBOUNCE_MS = 10000;  // one event per TEST press
constexpr uint32_t RF_BOOT_QUIET_MS = 3000;          // boot transients look like RF
constexpr uint32_t RF_PPM_EVENT_INTERVAL_MS = 60000;  // background P frames: max 1/min

// RF capture engine constants (engine proven in the RFProbe sketch).
// RCSwitch cannot decode this alarm: the confirmed Daytech TEST burst is
// a ~65 ms train of ~60 slots (~1 ms carrier, gaps < 0.4 ms, occasional
// merged multi-ms carriers). The alarm also sends pulse-distance frames
// (short ~50 us marks, gaps at multiples of ~0.5 ms); both shapes are
// matched below. The receiver's mark/space polarity drifts between
// bursts, so matching ignores which level the pulses sit on.
constexpr uint16_t RF_GAP_US = 5000;         // silence that ends a burst
constexpr uint16_t RF_GLITCH_US = 25;        // spikes below this are noise
constexpr size_t RF_BURST_MAX = 256;         // pulses kept per burst
constexpr size_t RF_RING_SIZE = 4096;        // power of two
constexpr size_t RF_MIN_BURST_PULSES = 12;   // fewer pulses => noise
constexpr size_t RF_SLOTS_REQUIRED = 30;     // slot-train trigger threshold
constexpr size_t RF_SLOTS_DIRECT_REQUIRED = 20;  // real (non-merged) slots
constexpr size_t RF_PPM_PAIRS_REQUIRED = 15; // pulse-distance threshold
constexpr uint16_t RF_SLOT_MIN_US = 700;
constexpr uint16_t RF_SLOT_MAX_US = 1400;
constexpr uint16_t RF_SLOT_GAP_MAX_US = 400;
constexpr uint16_t RF_MERGED_SLOT_MAX_US = 12000;
constexpr uint16_t RF_PPM_MARK_MAX_US = 200;
constexpr uint16_t RF_PPM_GAP_MIN_US = 400;
constexpr unsigned int RF_PROTOCOL_FINGERPRINT = 200;  // "Daytech OOK"

volatile uint16_t s_ringWidth[RF_RING_SIZE];
volatile bool s_ringLevel[RF_RING_SIZE];
volatile size_t s_ringHead = 0;  // next write slot (ISR)
volatile size_t s_ringTail = 0;  // next read slot (loop)
volatile uint32_t s_lastEdgeUs = 0;
volatile bool s_ringOverflow = false;

uint16_t s_burstWidth[RF_BURST_MAX];
bool s_burstLevel[RF_BURST_MAX];
size_t s_burstLen = 0;

uint16_t s_cleanWidth[RF_BURST_MAX];
bool s_cleanLevel[RF_BURST_MAX];
size_t s_cleanLen = 0;

// Wi-Fi transmissions raise broadband EMI on the unshielded RX module;
// bursts that overlap a TX window are noise and get discarded.
uint32_t s_burstStartMs = 0;  // millis() when the current burst began
uint32_t s_txGuardStartMs = 0;
uint32_t s_txGuardEndMs = 0;
bool s_txGuardActive = false;

HardwareSerial gpsSerial(2);
GpsRmcPosition gpsPosition = {false, 0.0, 0.0};
uint32_t lastValidGpsFixMs = 0;
char gpsLine[GPS_LINE_CAPACITY];
size_t gpsLineLength = 0;

String pendingEvents[PENDING_EVENT_CAPACITY];
size_t pendingHead = 0;
size_t pendingTail = 0;
size_t pendingCount = 0;

uint32_t lastWifiAttemptMs = 0;
uint32_t lastHeartbeatAttemptMs = 0;
uint32_t lastEventAttemptMs = 0;
uint32_t lastRfTriggerMs = 0;
bool wifiConnectStarted = false;
bool timeSyncStarted = false;
uint32_t lastTimeSyncAttemptMs = 0;
bool hasRfTrigger = false;
bool hasLastPpmEvent = false;
uint32_t lastPpmEventMs = 0;

bool gpsHasFix() {
  return gpsPosition.hasFix && (millis() - lastValidGpsFixMs) <= GPS_FIX_TIMEOUT_MS;
}

bool wifiConfigured() {
  return FIRELINK_WIFI_SSID[0] != '\0' &&
         strcmp(FIRELINK_WIFI_SSID, "CHANGE_ME") != 0;
}

bool accessTokenConfigured() {
  return FIRELINK_ACCESS_CLIENT_ID[0] != '\0' &&
         strcmp(FIRELINK_ACCESS_CLIENT_ID, "CHANGE_ME") != 0 &&
         FIRELINK_ACCESS_CLIENT_SECRET[0] != '\0' &&
         strcmp(FIRELINK_ACCESS_CLIENT_SECRET, "CHANGE_ME") != 0;
}

bool systemClockReady() {
  return time(nullptr) >= MIN_VALID_TLS_TIME;
}

void startTimeSyncIfNeeded() {
  if (WiFi.status() != WL_CONNECTED || systemClockReady()) {
    return;
  }

  const uint32_t now = millis();
  if (timeSyncStarted && (now - lastTimeSyncAttemptMs) < TIME_SYNC_RETRY_INTERVAL_MS) {
    return;
  }

  configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
  timeSyncStarted = true;
  lastTimeSyncAttemptMs = now;
  Serial.println("Starting NTP sync for HTTPS certificate verification.");
}

String endpoint(const char *path) {
  String base = FIRELINK_SERVER_BASE_URL;
  while (base.endsWith("/")) {
    base.remove(base.length() - 1);
  }
  return base + path;
}

String makeEventId() {
  String eventId;
  eventId.reserve(56);
  eventId += FIRELINK_DEVICE_ID;
  eventId += "-";
  eventId += String(static_cast<uint32_t>(esp_random()), HEX);
  eventId += "-";
  eventId += String(millis());
  return eventId;
}

void appendGpsFields(String &payload) {
  const bool fix = gpsHasFix();
  payload += "\"gps_fix\":";
  payload += fix ? "true" : "false";
  payload += ",\"latitude\":";
  payload += fix ? String(gpsPosition.latitude, 6) : String("null");
  payload += ",\"longitude\":";
  payload += fix ? String(gpsPosition.longitude, 6) : String("null");
}

String makeEventPayload(const String &fingerprint, unsigned int symbols) {
  String payload;
  payload.reserve(240);
  payload += "{\"event_id\":\"";
  payload += makeEventId();
  payload += "\",\"device_id\":\"";
  payload += FIRELINK_DEVICE_ID;
  payload += "\",\"event_kind\":\"signal_received\",\"rf_code\":\"";
  payload += fingerprint;
  payload += "\",\"rf_protocol\":";
  payload += String(RF_PROTOCOL_FINGERPRINT);
  payload += ",\"rf_bit_length\":";
  payload += String(symbols > 64 ? 64 : symbols);
  payload += ",";
  appendGpsFields(payload);
  payload += ",\"device_uptime_ms\":";
  payload += String(millis());
  payload += "}";
  return payload;
}

String makeHeartbeatPayload() {
  String payload;
  payload.reserve(160);
  payload += "{\"device_id\":\"";
  payload += FIRELINK_DEVICE_ID;
  payload += "\",";
  appendGpsFields(payload);
  payload += ",\"device_uptime_ms\":";
  payload += String(millis());
  payload += "}";
  return payload;
}

bool enqueueEvent(const String &payload) {
  if (pendingCount >= PENDING_EVENT_CAPACITY) {
    Serial.println("Event queue full; newest event was not queued.");
    return false;
  }
  pendingEvents[pendingTail] = payload;
  pendingTail = (pendingTail + 1) % PENDING_EVENT_CAPACITY;
  ++pendingCount;
  return true;
}

template <typename ClientType>
bool postJsonWithClient(ClientType &client, const String &url,
                        const String &payload, bool useAccessToken) {
  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.println("Could not start local HTTP request.");
    return false;
  }

  http.setTimeout(3000);
  http.addHeader("Content-Type", "application/json");
  if (useAccessToken) {
    http.addHeader("CF-Access-Client-Id", FIRELINK_ACCESS_CLIENT_ID);
    http.addHeader("CF-Access-Client-Secret", FIRELINK_ACCESS_CLIENT_SECRET);
  }
  const int status = http.POST(payload);
  http.end();
  return status >= 200 && status < 300;
}

bool postJsonInner(const char *path, const String &payload) {
  const String url = endpoint(path);
  const bool useHttps = url.startsWith("https://");
  if (!useHttps && !url.startsWith("http://")) {
    Serial.println("Server URL must start with http:// or https://.");
    return false;
  }

  if (useHttps) {
    if (!accessTokenConfigured()) {
      Serial.println("Cloudflare Access service token is not configured.");
      return false;
    }
    startTimeSyncIfNeeded();
    if (!systemClockReady()) {
      Serial.println("Waiting for synchronized time before HTTPS request.");
      return false;
    }

    NetworkClientSecure client;
    client.useBuiltinCACertBundle();
    return postJsonWithClient(client, url, payload, true);
  }

  WiFiClient client;
  return postJsonWithClient(client, url, payload, false);
}

bool postJson(const char *path, const String &payload) {
  // Flag the TX window so RF bursts overlapping it (EMI noise) are
  // discarded; +300 ms covers AGC recovery after the transmission.
  s_txGuardStartMs = millis();
  s_txGuardActive = true;
  const bool ok = postJsonInner(path, payload);
  s_txGuardEndMs = millis() + 300;
  s_txGuardActive = false;
  return ok;
}

void startWifiIfNeeded() {
  if (!wifiConfigured() || WiFi.status() == WL_CONNECTED) {
    return;
  }

  const uint32_t now = millis();
  if (wifiConnectStarted && (now - lastWifiAttemptMs) < WIFI_RETRY_INTERVAL_MS) {
    return;
  }

  lastWifiAttemptMs = now;
  if (!wifiConnectStarted) {
    Serial.println("Connecting to local Wi-Fi…");
    WiFi.begin(FIRELINK_WIFI_SSID, FIRELINK_WIFI_PASSWORD);
    wifiConnectStarted = true;
  } else {
    Serial.println("Retrying local Wi-Fi connection…");
    WiFi.reconnect();
  }
}

void serviceNetwork() {
  startWifiIfNeeded();
  if (WiFi.status() != WL_CONNECTED) {
    timeSyncStarted = false;
    return;
  }

  startTimeSyncIfNeeded();
  const uint32_t now = millis();
  if ((now - lastHeartbeatAttemptMs) >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeatAttemptMs = now;
    if (!postJson("/api/heartbeat", makeHeartbeatPayload())) {
      Serial.println("Heartbeat failed; it will retry on the next interval.");
    }
  }

  if (pendingCount > 0 && (now - lastEventAttemptMs) >= HTTP_RETRY_INTERVAL_MS) {
    lastEventAttemptMs = now;
    if (postJson("/api/events", pendingEvents[pendingHead])) {
      pendingEvents[pendingHead] = String();
      pendingHead = (pendingHead + 1) % PENDING_EVENT_CAPACITY;
      --pendingCount;
      Serial.println("Alarm signal stored by local server.");
    } else {
      Serial.println("Event upload failed; keeping it queued in RAM.");
    }
  }
}

void handleGpsLine() {
  gpsLine[gpsLineLength] = '\0';
  GpsRmcPosition parsed = gpsPosition;
  if (parseGpsRmc(gpsLine, &parsed)) {
    gpsPosition = parsed;
    if (parsed.hasFix) {
      lastValidGpsFixMs = millis();
    }
  }
  gpsLineLength = 0;
}

void readGps() {
  while (gpsSerial.available() > 0) {
    const char value = static_cast<char>(gpsSerial.read());
    if (value == '\n') {
      handleGpsLine();
    } else if (value == '\r') {
      continue;
    } else if (gpsLineLength < GPS_LINE_CAPACITY - 1) {
      gpsLine[gpsLineLength++] = value;
    } else {
      gpsLineLength = 0;
    }
  }

  if (gpsPosition.hasFix && (millis() - lastValidGpsFixMs) > GPS_FIX_TIMEOUT_MS) {
    gpsPosition.hasFix = false;
  }
}

void IRAM_ATTR onRfEdge() {
  const uint32_t now = micros();
  const uint32_t width = now - s_lastEdgeUs;
  s_lastEdgeUs = now;
  const size_t head = s_ringHead;
  const size_t next = (head + 1) & (RF_RING_SIZE - 1);
  if (next == s_ringTail) {  // loop fell behind; drop this edge and flag
    s_ringOverflow = true;
    return;
  }
  s_ringWidth[head] = static_cast<uint16_t>(width > 65535u ? 65535u : width);
  s_ringLevel[head] = !digitalRead(RF_DATA_PIN);  // level that just ENDED (lasted `width`)
  s_ringHead = next;
}

void resetRfBurst() {
  s_burstLen = 0;
}

// Fold sub-25 us noise spikes into their neighbours and rejoin pulses
// split by those spikes (the regen receiver emits them between real
// pulses).
void cleanRfBurst() {
  s_cleanLen = 0;
  for (size_t i = 0; i < s_burstLen; i++) {
    if (s_burstWidth[i] < RF_GLITCH_US) {
      if (s_cleanLen > 0) s_cleanWidth[s_cleanLen - 1] += s_burstWidth[i];
      continue;
    }
    if (s_cleanLen > 0 && s_cleanLevel[s_cleanLen - 1] == s_burstLevel[i]) {
      s_cleanWidth[s_cleanLen - 1] += s_burstWidth[i];
      continue;
    }
    s_cleanWidth[s_cleanLen] = s_burstWidth[i];
    s_cleanLevel[s_cleanLen] = s_burstLevel[i];
    s_cleanLen++;
  }
}

// Real pulse-distance frames put their gaps on a ~0.5 ms unit grid; EMI
// noise does not. Try the smallest gaps as unit candidates (like the
// RFProbe decoder) and require most gaps to sit on the grid.
bool ppmGapsOnGrid(const uint16_t *gaps, size_t k) {
  static uint16_t sortedG[RF_BURST_MAX];
  size_t m = 0;
  for (size_t i = 0; i < k; i++) {
    if (gaps[i] <= 3000) sortedG[m++] = gaps[i];
  }
  if (m < RF_PPM_PAIRS_REQUIRED) {
    return false;
  }
  for (size_t i = 1; i < m; i++) {  // insertion sort, small array
    const uint16_t key = sortedG[i];
    size_t x = i;
    while (x > 0 && sortedG[x - 1] > key) {
      sortedG[x] = sortedG[x - 1];
      x--;
    }
    sortedG[x] = key;
  }
  size_t bestOn = 0;
  for (size_t c = 0; c < m && c < 8; c++) {
    const uint16_t unit = sortedG[c];
    if (unit < 150) continue;  // too small: noise floor
    size_t on = 0;
    for (size_t i = 0; i < m; i++) {
      const uint16_t n = (sortedG[i] + unit / 2) / unit;
      if (n == 0) continue;
      int32_t err = static_cast<int32_t>(sortedG[i]) - static_cast<int32_t>(n) * unit;
      if (err < 0) err = -err;
      if (err <= unit / 3) on++;
    }
    if (on > bestOn) bestOn = on;
  }
  return bestOn * 4 >= m * 3;  // >= 75% of the short gaps on the unit grid
}

// True when the burst matches the confirmed Daytech TEST shape. Sets
// `fingerprint` (e.g. "S63" for a 63-slot train, "P24" for a 24-pair
// pulse-distance frame) and `symbols` for rf_bit_length.
bool matchDaytechFingerprint(String &fingerprint, unsigned int &symbols) {
  cleanRfBurst();
  if (s_cleanLen < RF_MIN_BURST_PULSES) {
    return false;
  }
  static uint16_t ppmGaps[RF_BURST_MAX];
  size_t slots = 0;
  size_t directSlots = 0;
  size_t ppmPairs = 0;
  for (size_t i = 0; i + 1 < s_cleanLen; i++) {
    const uint16_t width = s_cleanWidth[i];
    const uint16_t next = s_cleanWidth[i + 1];
    if (width >= RF_SLOT_MIN_US && width <= RF_SLOT_MAX_US) {
      if (next < RF_SLOT_GAP_MAX_US) {  // carrier + short gap = one slot
        slots++;
        directSlots++;
        i++;
        continue;
      }
    } else if (width > RF_SLOT_MAX_US && width < RF_MERGED_SLOT_MAX_US) {
      slots += (width + 500) / 1000;  // merged multi-slot carrier
      continue;
    }
    if (width <= RF_PPM_MARK_MAX_US && next >= RF_PPM_GAP_MIN_US) {
      ppmGaps[ppmPairs++] = next;
      i++;
    }
  }
  // The direct-slot floor keeps pulse-distance frames (whose noise-folded
  // gaps can look like merged carriers) out of the slot-train class.
  if (directSlots >= RF_SLOTS_DIRECT_REQUIRED && slots >= RF_SLOTS_REQUIRED) {
    fingerprint = "S" + String(static_cast<unsigned long>(slots));
    symbols = slots;
    return true;
  }
  if (ppmPairs >= RF_PPM_PAIRS_REQUIRED && ppmGapsOnGrid(ppmGaps, ppmPairs)) {
    fingerprint = "P" + String(static_cast<unsigned long>(ppmPairs));
    symbols = ppmPairs;
    return true;
  }
  return false;
}

void finishRfBurst() {
  // Bursts in the first seconds after boot are power/Wi-Fi transients,
  // not real RF.
  if (s_burstLen >= RF_MIN_BURST_PULSES && millis() >= RF_BOOT_QUIET_MS) {
    const uint32_t now = millis();
    const bool txOverlap = (s_txGuardActive && s_txGuardStartMs <= now) ||
                           s_txGuardEndMs >= s_burstStartMs;
    if (txOverlap) {  // captured during Wi-Fi TX: broadband EMI noise
      Serial.println("RF burst discarded: overlaps Wi-Fi transmission.");
      resetRfBurst();
      return;
    }
    String fingerprint;
    unsigned int symbols = 0;
    if (matchDaytechFingerprint(fingerprint, symbols)) {
      // Pulse-distance frames also arrive while nobody pressed TEST
      // (supervision frames or ambient noise), so they are rate limited;
      // slot-train frames (S) have only ever shown up on TEST presses.
      const bool pulseDistance = fingerprint.startsWith("P");
      const bool debounced = hasRfTrigger && (now - lastRfTriggerMs) < RF_DEBOUNCE_MS;
      const bool rateLimited = pulseDistance && hasLastPpmEvent &&
                               (now - lastPpmEventMs) < RF_PPM_EVENT_INTERVAL_MS;
      if (pulseDistance) {
        hasLastPpmEvent = true;
        lastPpmEventMs = now;
      }
      if (debounced || rateLimited) {
        Serial.print("Daytech signal matched (");
        Serial.print(fingerprint);
        Serial.println(rateLimited
          ? "); logged only (background-frame rate limit)."
          : "); suppressed by debounce.");
      } else {
        hasRfTrigger = true;
        lastRfTriggerMs = now;
        Serial.print("Daytech signal matched (");
        Serial.print(fingerprint);
        Serial.println("); event queued.");
        enqueueEvent(makeEventPayload(fingerprint, symbols));
      }
    }
  }
  resetRfBurst();
}

void drainRfBursts() {
  size_t head;
  noInterrupts();
  head = s_ringHead;
  interrupts();

  while (s_ringTail != head) {
    const uint16_t w = s_ringWidth[s_ringTail];
    const bool lvl = s_ringLevel[s_ringTail];
    s_ringTail = (s_ringTail + 1) & (RF_RING_SIZE - 1);

    if (w > RF_GAP_US) {
      finishRfBurst();
    } else if (s_burstLen < RF_BURST_MAX) {
      if (s_burstLen == 0) {
        s_burstStartMs = millis();
      }
      s_burstWidth[s_burstLen] = w;
      s_burstLevel[s_burstLen] = lvl;
      s_burstLen++;
    }
  }

  if (s_ringOverflow) {  // ISR lapped us; widths are unreliable, drop everything
    noInterrupts();
    s_ringOverflow = false;
    s_ringTail = s_ringHead;
    interrupts();
    resetRfBurst();
  }
}
}

void setup() {
  Serial.begin(115200);
  delay(250);

  pinMode(RF_DATA_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(RF_DATA_PIN), onRfEdge, CHANGE);
  gpsSerial.begin(9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);

  Serial.println();
  Serial.println("FireLink local monitor");
  Serial.print("Device ID: ");
  Serial.println(FIRELINK_DEVICE_ID);
  Serial.println("Use the smoke alarm TEST button for RF checks; do not create smoke.");
  Serial.println("Matching the confirmed Daytech signal fingerprint; unknown bursts are ignored.");
  if (!wifiConfigured()) {
    Serial.println("Wi-Fi is not configured. Copy secrets.example.h to secrets.h and edit it.");
  }
  startWifiIfNeeded();
}

void loop() {
  readGps();
  drainRfBursts();
  serviceNetwork();
  delay(2);
}
