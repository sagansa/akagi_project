#include <Arduino.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <RCSwitch.h>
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
constexpr uint32_t RF_DEBOUNCE_MS = 2500;

RCSwitch receiver;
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
uint32_t lastRfEventMs = 0;
unsigned long lastRfCode = 0;
unsigned int lastRfProtocol = 0;
unsigned int lastRfBits = 0;
bool wifiConnectStarted = false;
bool timeSyncStarted = false;
uint32_t lastTimeSyncAttemptMs = 0;
bool hasLastRfEvent = false;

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

String makeEventPayload(unsigned long code, unsigned int protocol, unsigned int bitLength) {
  String payload;
  payload.reserve(240);
  payload += "{\"event_id\":\"";
  payload += makeEventId();
  payload += "\",\"device_id\":\"";
  payload += FIRELINK_DEVICE_ID;
  payload += "\",\"event_kind\":\"";
  payload += code == 0 ? "unknown" : "signal_received";
  payload += "\",\"rf_code\":";
  if (code == 0) {
    payload += "null";
  } else {
    payload += "\"";
    payload += String(code);
    payload += "\"";
  }
  payload += ",\"rf_protocol\":";
  payload += String(protocol);
  payload += ",\"rf_bit_length\":";
  payload += String(bitLength);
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

bool postJson(const char *path, const String &payload) {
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

void readReceiver() {
  if (!receiver.available()) {
    return;
  }

  const unsigned long code = receiver.getReceivedValue();
  const unsigned int bitLength = receiver.getReceivedBitlength();
  const unsigned int protocol = receiver.getReceivedProtocol();
  const uint32_t now = millis();
  const bool duplicate = hasLastRfEvent && code == lastRfCode &&
                         protocol == lastRfProtocol && bitLength == lastRfBits &&
                         (now - lastRfEventMs) < RF_DEBOUNCE_MS;

  receiver.resetAvailable();
  if (duplicate) {
    return;
  }

  hasLastRfEvent = true;
  lastRfCode = code;
  lastRfProtocol = protocol;
  lastRfBits = bitLength;
  lastRfEventMs = now;

  Serial.print("RF received; code=");
  Serial.print(code);
  Serial.print(" bits=");
  Serial.print(bitLength);
  Serial.print(" protocol=");
  Serial.println(protocol);
  enqueueEvent(makeEventPayload(code, protocol, bitLength));
}
}

void setup() {
  Serial.begin(115200);
  delay(250);

  pinMode(RF_DATA_PIN, INPUT);
  receiver.enableReceive(digitalPinToInterrupt(RF_DATA_PIN));
  gpsSerial.begin(9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);

  Serial.println();
  Serial.println("FireLink local monitor");
  Serial.print("Device ID: ");
  Serial.println(FIRELINK_DEVICE_ID);
  Serial.println("Use the smoke alarm TEST button for RF checks; do not create smoke.");
  if (!wifiConfigured()) {
    Serial.println("Wi-Fi is not configured. Copy secrets.example.h to secrets.h and edit it.");
  }
  startWifiIfNeeded();
}

void loop() {
  readGps();
  readReceiver();
  serviceNetwork();
  delay(2);
}
