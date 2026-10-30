#pragma once
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLE2902.h>
#include <cJSON.h>
#include <atomic>
#include "BleGesture.h"
#include "LineFraming.h"
#include "DebugWatermark.h"

// FBOX protocol v1. UTF-8 JSON lines, 4096-byte limit, one outstanding request.
// BLE callbacks must never access NVS, the display, or mutable application state.
namespace control {
constexpr const char* SERVICE = "fbb00001-6a50-4f42-8a21-65b079080001";
constexpr const char* RX = "fbb00002-6a50-4f42-8a21-65b079080001";
constexpr const char* TX = "fbb00003-6a50-4f42-8a21-65b079080001";
constexpr size_t LIMIT = 4096;
enum Channel : uint8_t { NONE, USB, BLE };
struct Message { Channel channel; uint32_t generation; char data[LIMIT + 1]; };
QueueHandle_t incoming = nullptr;
std::atomic<bool> connected{false}, secure{false}, disconnected{false};
std::atomic<uint32_t> generation{0}, passkey{0}, pairUntil{0};
BLEServer* server = nullptr;
BLECharacteristic* tx = nullptr;
bool initialized = false, advertising = false;
fbox::BleGesture gesture;
Channel owner = NONE;
uint32_t heartbeatAt = 0, telemetryAt = 0, imuAt = 0;
bool subscribe = false, debug = false, ledPreview = false;
float relative[3] = {}, gravity[2] = {};
int simulatedCo2 = -1, simulatedWeather = -1;
String savedConfig;
uint32_t revision = 1;
struct TimerSnapshot { bool dashboard, running, focus; int minutes; uint32_t start; } timer;
String blePending;
size_t bleOffset = 0;
uint32_t bleSentAt = 0, rebootToken = 0, rebootAt = 0;
bool overlayWasShown = false;
bool configPendingRestart = false;
uint32_t overlayAt = 0;

struct Json {
  cJSON* value;
  explicit Json(cJSON* v = nullptr) : value(v) {}
  ~Json() { cJSON_Delete(value); }
  Json(const Json&) = delete;
};
const cJSON* item(const cJSON* o, const char* k) { return cJSON_GetObjectItemCaseSensitive(o, k); }
const char* str(const cJSON* o, const char* k, const char* fallback = "") {
  auto v = item(o, k); return cJSON_IsString(v) ? v->valuestring : fallback;
}
int num(const cJSON* o, const char* k, int fallback = 0) {
  auto v = item(o, k); return cJSON_IsNumber(v) ? v->valueint : fallback;
}
String encode(const cJSON* o) { char* p = cJSON_PrintUnformatted(o); String s(p ? p : "{}"); cJSON_free(p); return s; }
void add(cJSON* o, const char* k, const char* v) { cJSON_AddStringToObject(o, k, v); }
void add(cJSON* o, const char* k, double v) { cJSON_AddNumberToObject(o, k, v); }
void flag(cJSON* o, const char* k, bool v) { cJSON_AddBoolToObject(o, k, v); }

/** Byte framing discards the entire oversized frame, never parses its suffix. */
struct Framer {
  Message packet{}; size_t length = 0; bool overflow = false;
  void clear() { length = 0; overflow = false; }
  void feed(const uint8_t* bytes, size_t count, Channel channel) {
    for (size_t i = 0; i < count; ++i) {
      if (fbox::feedLine(bytes[i], packet.data, LIMIT, length, overflow)) {
          packet.channel = channel; packet.generation = generation.load();
          xQueueSend(incoming, &packet, 0); // Queue copies bytes; no 4 KB callback-stack allocation.
      }
    }
  }
} usbFrame, bleFrame;

class ServerEvents : public BLEServerCallbacks {
  void onConnect(BLEServer*) override {
    generation.fetch_add(1); secure = false; connected = true; bleFrame.clear();
  }
  void onDisconnect(BLEServer*) override {
    secure = false; connected = false; disconnected = true; pairUntil = 0;
    generation.fetch_add(1); bleFrame.clear();
  }
};
class SecurityEvents : public BLESecurityCallbacks {
  void onPassKeyNotify(uint32_t code) override { passkey = code; pairUntil = millis() + 60000; }
  bool onSecurityRequest() override { return true; }
  bool onConfirmPIN(uint32_t) override { return false; } // DisplayOnly, never Just Works confirmation.
#if defined(CONFIG_BLUEDROID_ENABLED)
  void onAuthenticationComplete(esp_ble_auth_cmpl_t result) override {
    secure = result.success && (result.auth_mode & ESP_LE_AUTH_REQ_MITM); pairUntil = 0;
  }
#else
  void onAuthenticationComplete(ble_gap_conn_desc* desc, int status) override {
    secure = status == 0 && desc && desc->sec_state.encrypted && desc->sec_state.authenticated;
    pairUntil = 0;
  }
#endif
};
class InputEvents : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* characteristic) override {
    if (!secure.load()) return;
    String bytes = characteristic->getValue();
    bleFrame.feed(reinterpret_cast<const uint8_t*>(bytes.c_str()), bytes.length(), BLE);
  }
};

void beginBle() {
  if (initialized) return;
  static ServerEvents serverEvents;
  static SecurityEvents securityEvents;
  static InputEvents inputEvents;
  BLEDevice::init(String("FBOX-") + hostname);
  BLESecurity::setAuthenticationMode(true, true, true);
  BLESecurity::setForceAuthentication(true);
  BLESecurity::setCapability(ESP_IO_CAP_OUT);
  BLESecurity::setKeySize(16);
  BLESecurity::setPassKey(false);
  BLESecurity::regenPassKeyOnConnect(true);
  BLEDevice::setSecurityCallbacks(&securityEvents);
  server = BLEDevice::createServer(); server->setCallbacks(&serverEvents);
  auto service = server->createService(SERVICE);
  auto rx = service->createCharacteristic(RX, BLECharacteristic::PROPERTY_WRITE |
    BLECharacteristic::PROPERTY_WRITE_ENC | BLECharacteristic::PROPERTY_WRITE_AUTHEN);
#if defined(CONFIG_BLUEDROID_ENABLED)
  rx->setAccessPermissions(ESP_GATT_PERM_WRITE_ENC_MITM);
#endif
  rx->setCallbacks(&inputEvents);
  tx = service->createCharacteristic(TX, BLECharacteristic::PROPERTY_NOTIFY);
  tx->addDescriptor(new BLE2902());
  service->start();
  BLEDevice::getAdvertising()->addServiceUUID(SERVICE);
  BLEDevice::getAdvertising()->setScanResponse(true);
  initialized = true;
}

void send(Channel channel, const cJSON* message) {
  String line = encode(message) + "\n";
  if (channel == USB) { Serial.print(String("@FBOX ") + line); }
  else if (connected && secure && blePending.isEmpty()) { blePending = line; bleOffset = 0; }
}
void reply(Channel channel, int id, const char* error, cJSON* result = nullptr) {
  Json response(cJSON_CreateObject()); add(response.value, "v", 1.0); add(response.value, "id", double(id));
  flag(response.value, "ok", !error);
  if (error) add(response.value, "error", error);
  if (result) cJSON_AddItemToObject(response.value, "data", result);
  send(channel, response.value);
}

/** Persist all new settings in one NVS string. A failed commit keeps the previous config.
 * Legacy namespaces are read only for migration; credentials never appear in telemetry.
 */
cJSON* currentConfig(bool secrets) {
  auto out = cJSON_CreateObject(); add(out, "revision", double(revision));
  add(out, "name", hostname); add(out, "focusMinutes", double(focusMinutes)); add(out, "breakMinutes", double(breakMinutes));
  flag(out, "hasWeatherKey", amapKey[0] != 0);
  if (secrets) add(out, "weatherKey", amapKey);
  auto networks = cJSON_AddArrayToObject(out, "wifi");
  for (int i = 0; i < cfgCnt; ++i) {
    auto net = cJSON_CreateObject(); add(net, "ssid", cfgSSID[i].c_str());
    flag(net, "hasPassword", !cfgPass[i].isEmpty());
    if (secrets) add(net, "password", cfgPass[i].c_str());
    cJSON_AddItemToArray(networks, net);
  }
  auto led = cJSON_AddObjectToObject(out, "led");
  add(led, "mode", double(ledMode)); add(led, "r", double(ledR)); add(led, "g", double(ledG));
  add(led, "b", double(ledB)); add(led, "brightness", double(ledBri));
  return out;
}
void applyConfig(const cJSON* config) {
  strlcpy(hostname, str(config, "name", "Clock"), sizeof(hostname));
  strlcpy(amapKey, str(config, "weatherKey"), sizeof(amapKey));
  focusMinutes = num(config, "focusMinutes", 30); breakMinutes = num(config, "breakMinutes", 5);
  revision = num(config, "revision", 1);
  auto wifi = item(config, "wifi"); cfgCnt = min(5, cJSON_GetArraySize(wifi));
  for (int i = 0; i < 5; ++i) {
    auto n = cJSON_GetArrayItem(wifi, i); cfgSSID[i] = str(n, "ssid"); cfgPass[i] = str(n, "password");
  }
  auto led = item(config, "led"); ledMode = num(led, "mode"); ledR = num(led, "r");
  ledG = num(led, "g"); ledB = num(led, "b"); ledBri = num(led, "brightness", 120);
  applyLedConfig();
}
bool integer(const cJSON* o, const char* k, int low, int high) {
  auto v = item(o, k); return cJSON_IsNumber(v) && v->valuedouble == v->valueint && v->valueint >= low && v->valueint <= high;
}
bool validLed(const cJSON* led) {
  return integer(led, "mode", 0, 1) && integer(led, "r", 0, 255) && integer(led, "g", 0, 255) &&
    integer(led, "b", 0, 255) && integer(led, "brightness", 0, 255);
}
const char* prepareConfig(cJSON* candidate) {
  if (!integer(candidate, "revision", 1, 2147483646) || num(candidate, "revision") != int(revision)) return "STALE_REVISION";
  const char* name = str(candidate, "name"); size_t n = strlen(name);
  if (!n || n > 31 || name[0] == '-' || name[n-1] == '-') return "INVALID_NAME";
  for (size_t i = 0; i < n; ++i) if (!isalnum((unsigned char)name[i]) && name[i] != '-') return "INVALID_NAME";
  if (!integer(candidate, "focusMinutes", 1, 180) || !integer(candidate, "breakMinutes", 1, 60) || !validLed(item(candidate, "led"))) return "INVALID_CONFIG";
  if (!item(candidate, "weatherKey")) cJSON_AddStringToObject(candidate, "weatherKey", amapKey);
  if (!cJSON_IsString(item(candidate, "weatherKey")) || strlen(str(candidate, "weatherKey")) > 47) return "INVALID_WEATHER_KEY";
  auto nets = cJSON_GetObjectItemCaseSensitive(candidate, "wifi");
  if (!cJSON_IsArray(nets) || cJSON_GetArraySize(nets) > 5) return "INVALID_WIFI";
  for (int i = 0; i < cJSON_GetArraySize(nets); ++i) {
    auto net = cJSON_GetArrayItem(nets, i); const char* ssid = str(net, "ssid");
    if (!*ssid || strlen(ssid) > 32) return "INVALID_SSID";
    for (int j = 0; j < i; ++j) if (strcmp(ssid, str(cJSON_GetArrayItem(nets, j), "ssid")) == 0) return "DUPLICATE_SSID";
    if (!item(net, "password")) {
      const char* old = "";
      for (int j = 0; j < cfgCnt; ++j) if (cfgSSID[j] == ssid) old = cfgPass[j].c_str();
      cJSON_AddStringToObject(net, "password", old);
    }
    if (!cJSON_IsString(item(net, "password"))) return "INVALID_PASSWORD";
    size_t length = strlen(str(net, "password"));
    if (length && (length < 8 || length > 63)) return "INVALID_PASSWORD";
  }
  cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(candidate, "revision"), revision + 1);
  return nullptr;
}
void restoreLed() {
  if (!ledPreview) return;
  Json config(cJSON_Parse(savedConfig.c_str()));
  if (config.value) {
    auto led = item(config.value, "led"); ledMode = num(led, "mode"); ledR = num(led, "r");
    ledG = num(led, "g"); ledB = num(led, "b"); ledBri = num(led, "brightness"); applyLedConfig();
  }
  ledPreview = false;
}
void redraw() {
  if (dashboardMode) { setRotationFix(0); drawStaticUI(); drawWeather(); drawValues(); updateClock(); }
  else { setRotationFix(pomoIsFocus ? 1 : 3); drawPomodoroUI(); pMin = pSec = prevOverSec = -1; prevAngle = 0; }
}
void exitDebug() {
  if (!debug) return;
  debug = false; simulatedCo2 = simulatedWeather = -1;
  dashboardMode = timer.dashboard; pomoRunning = timer.running; pomoIsFocus = timer.focus;
  pomoMinutes = timer.minutes; pomoStart = timer.start;
  alertState = -1; buzzEnd = 0; ledcWriteTone(BUZZER_PIN, 0); applyLedConfig();
  redraw(); // Original monotonic start retained, so elapsed time is not lost.
}
void release() {
  exitDebug(); restoreLed(); owner = NONE; subscribe = false; rebootToken = 0;
  usbFrame.clear(); xQueueReset(incoming);
}
cJSON* telemetry() {
  auto data = cJSON_CreateObject(); add(data, "uptimeMs", double(millis()));
  flag(data, "imuValid", millis() - imuAt < 150); flag(data, "co2Ready", sensorReady && ens160Available);
  add(data, "temperature", double(temp)); add(data, "humidity", double(hum)); add(data, "co2", double(eco2));
  flag(data, "debug", debug); flag(data, "wifiConnected", WiFi.status() == WL_CONNECTED);
  add(data, "rssi", double(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : -127));
  auto accel = cJSON_AddArrayToObject(data, "accelG");
  auto gyro = cJSON_AddArrayToObject(data, "gyroDps");
  auto rel = cJSON_AddArrayToObject(data, "gyroRelativeDeg");
  for (int i = 0; i < 3; ++i) {
    cJSON_AddItemToArray(accel, cJSON_CreateNumber(imu[i] / ACC_LSB_PER_G));
    cJSON_AddItemToArray(gyro, cJSON_CreateNumber(imu[i+3] / GYRO_LSB_PER_DPS - gyroBias[i]));
    cJSON_AddItemToArray(rel, cJSON_CreateNumber(relative[i]));
  }
  auto accAngle = cJSON_AddArrayToObject(data, "gravityDeg");
  cJSON_AddItemToArray(accAngle, cJSON_CreateNumber(gravity[0])); cJSON_AddItemToArray(accAngle, cJSON_CreateNumber(gravity[1]));
  auto fused = cJSON_AddArrayToObject(data, "fusedDeg");
  cJSON_AddItemToArray(fused, cJSON_CreateNumber(gPitch)); cJSON_AddItemToArray(fused, cJSON_CreateNumber(gRoll));
  return data;
}

/** Dispatch only after transport authorization. The owner lease is exclusive across USB/BLE.
 * Claim does not trust a client-type string. Debug requires an explicit owner command;
 * BLE requires authenticated encryption, USB requires local physical serial access.
 */
void dispatch(const Message& message) {
  if (message.channel == BLE && (!secure || message.generation != generation)) return;
  Json request(cJSON_Parse(message.data));
  if (!request.value) { reply(message.channel, 0, "INVALID_JSON"); return; }
  int id = num(request.value, "id"); const char* cmd = str(request.value, "cmd"); auto args = item(request.value, "args");
  if (!integer(request.value, "id", 1, 2147483647) || num(request.value, "v") != 1) { reply(message.channel, id, "PROTOCOL_VERSION"); return; }
  if (!strcmp(cmd, "hello")) {
    auto data = cJSON_CreateObject(); add(data, "productId", "FZSZ"); add(data, "firmware", FW_TAG); add(data, "name", hostname);
    char device[24]; snprintf(device, sizeof(device), "%012llX", ESP.getEfuseMac()); add(data, "deviceId", device);
    add(data, "protocolVersion", 1.0);
    auto caps = cJSON_AddArrayToObject(data, "capabilities");
    for (auto cap : {"wifi", "weather", "led", "pomodoro", "imu", "debug", "system"}) cJSON_AddItemToArray(caps, cJSON_CreateString(cap));
    reply(message.channel, id, nullptr, data); return;
  }
  if (!strcmp(cmd, "session.claim")) {
    if (owner != NONE && owner != message.channel) { reply(message.channel, id, "BUSY"); return; }
    owner = message.channel; heartbeatAt = millis(); reply(owner, id, nullptr); return;
  }
  if (owner != message.channel) { reply(message.channel, id, "NOT_OWNER"); return; }
  heartbeatAt = millis();
  if (!strcmp(cmd, "ping")) reply(owner, id, nullptr);
  else if (!strcmp(cmd, "session.release")) { reply(owner, id, nullptr); release(); }
  else if (!strcmp(cmd, "config.get")) {
    // Read the last committed version, even while a preview or pending reboot exists.
    Json saved(cJSON_Parse(savedConfig.c_str()));
    auto config = saved.value ? cJSON_Duplicate(saved.value, true) : currentConfig(false);
    cJSON_DeleteItemFromObjectCaseSensitive(config, "hasWeatherKey");
    flag(config, "hasWeatherKey", strlen(str(config, "weatherKey")) > 0);
    cJSON_DeleteItemFromObjectCaseSensitive(config, "weatherKey");
    auto networks = cJSON_GetObjectItemCaseSensitive(config, "wifi");
    for (int i = 0; i < cJSON_GetArraySize(networks); ++i) {
      auto network = cJSON_GetArrayItem(networks, i);
      cJSON_DeleteItemFromObjectCaseSensitive(network, "hasPassword");
      flag(network, "hasPassword", strlen(str(network, "password")) > 0);
      cJSON_DeleteItemFromObjectCaseSensitive(network, "password");
    }
    flag(config, "restartRequired", configPendingRestart);
    reply(owner, id, nullptr, config);
  } else if (!strcmp(cmd, "config.save")) {
    if (configPendingRestart) { reply(owner, id, "RESTART_REQUIRED"); return; }
    if (debug) { reply(owner, id, "EXIT_DEBUG_FIRST"); return; }
    Json config(cJSON_Duplicate(args, true)); const char* error = prepareConfig(config.value);
    if (error) { reply(owner, id, error); return; }
    String value = encode(config.value); Preferences prefs;
    if (!prefs.begin("fbox", false)) { reply(owner, id, "STORAGE_ERROR"); return; }
    bool ok = prefs.putString("config", value) == value.length(); prefs.end();
    if (!ok) { reply(owner, id, "STORAGE_ERROR"); return; }
    // New config applies after an acknowledged, explicit reboot. No worker races with weatherKey.
    savedConfig = value; ledPreview = false; configPendingRestart = true;
    auto result = cJSON_CreateObject(); flag(result, "saved", true); flag(result, "restartRequired", true);
    add(result, "revision", double(revision + 1)); reply(owner, id, nullptr, result);
  } else if (!strcmp(cmd, "led.preview")) {
    if (configPendingRestart) { reply(owner, id, "RESTART_REQUIRED"); return; }
    if (!validLed(args)) { reply(owner, id, "INVALID_LED"); return; }
    ledMode = num(args, "mode"); ledR = num(args, "r"); ledG = num(args, "g"); ledB = num(args, "b"); ledBri = num(args, "brightness");
    ledPreview = true; applyLedConfig(); reply(owner, id, nullptr);
  } else if (!strcmp(cmd, "telemetry.get")) reply(owner, id, nullptr, telemetry());
  else if (!strcmp(cmd, "telemetry.subscribe")) { subscribe = cJSON_IsTrue(item(args, "enabled")); reply(owner, id, nullptr); }
  else if (!strcmp(cmd, "imu.zero")) { memset(relative, 0, sizeof(relative)); reply(owner, id, nullptr); }
  else if (!strcmp(cmd, "debug.enter")) {
    if (!debug) { timer = {dashboardMode, pomoRunning, pomoIsFocus, pomoMinutes, pomoStart}; debug = true; }
    reply(owner, id, nullptr);
  } else if (!strcmp(cmd, "debug.exit")) { exitDebug(); reply(owner, id, nullptr); }
  else if (!strcmp(cmd, "debug.set")) {
    if (!debug) { reply(owner, id, "DEBUG_NOT_ACTIVE"); return; }
    if (item(args, "co2") && !integer(args, "co2", -1, 5000)) { reply(owner, id, "INVALID_CO2"); return; }
    if (item(args, "weather") && !integer(args, "weather", -1, 14)) { reply(owner, id, "INVALID_WEATHER"); return; }
    const char* scene = str(args, "scene");
    if (*scene && strcmp(scene, "clock") && strcmp(scene, "focus") && strcmp(scene, "break") && strcmp(scene, "timeout")) { reply(owner, id, "INVALID_SCENE"); return; }
    simulatedCo2 = num(args, "co2", simulatedCo2); simulatedWeather = num(args, "weather", simulatedWeather);
    if (*scene) {
      buzzEnd = 0; ledcWriteTone(BUZZER_PIN, 0);
      if (!strcmp(scene, "clock")) { dashboardMode = true; pomoRunning = false; alertState = -1; }
      else { bool focus = strcmp(scene, "break") != 0; startPomodoro(focus ? focusMinutes : breakMinutes, focus ? 1 : 3, focus);
        if (!strcmp(scene, "timeout")) pomoStart = millis() - uint32_t(pomoMinutes) * 60000UL; }
    }
    redraw(); reply(owner, id, nullptr);
  } else if (!strcmp(cmd, "system.reboot")) {
    rebootToken = esp_random() & 0x7fffffff; if (!rebootToken) rebootToken = 1;
    auto result = cJSON_CreateObject(); add(result, "token", double(rebootToken)); reply(owner, id, nullptr, result);
  } else if (!strcmp(cmd, "system.reboot.confirm")) {
    if (!rebootToken || uint32_t(num(args, "token")) != rebootToken) { reply(owner, id, "INVALID_TOKEN"); return; }
    reply(owner, id, nullptr); rebootAt = millis() + 1500;
  } else reply(owner, id, "UNKNOWN_COMMAND");
}
} // namespace control

bool controlConnected() { return control::connected; }
bool controlDebugActive() { return control::debug; }
bool controlPairing() { uint32_t until = control::pairUntil; return until && int32_t(until - millis()) > 0; }
uint16_t controlCo2() { return control::debug && control::simulatedCo2 >= 0 ? control::simulatedCo2 : eco2; }
int controlWeatherIcon() { return control::debug && control::simulatedWeather >= 0 ? control::simulatedWeather : wIcon; }
const char* controlWeatherName() {
  static const char* names[] = {"Sunny","Fair","Cloudy","Fog","Drizzle","Lt Rain","Rain","Hv Rain","Shower","Freeze","Lt Snow","Snow","Hv Snow","Thunder","Hail"};
  return control::debug && control::simulatedWeather >= 0 ? names[control::simulatedWeather] : wName;
}
void controlInit() {
  using namespace control;
  incoming = xQueueCreate(3, sizeof(Message));
  Preferences prefs; prefs.begin("wifi", true); cfgCnt = constrain(prefs.getInt("cnt", 0), 0, 5);
  for (int i = 0; i < cfgCnt; ++i) { cfgSSID[i] = prefs.getString((String("ssid")+i).c_str()); cfgPass[i] = prefs.getString((String("pass")+i).c_str()); } prefs.end();
  prefs.begin("fbox", true); savedConfig = prefs.getString("config", ""); prefs.end();
  Json config(cJSON_Parse(savedConfig.c_str()));
  if (config.value) applyConfig(config.value);
  else { Json legacy(currentConfig(true)); savedConfig = encode(legacy.value); }
}
void controlImu(bool valid, float dt) {
  using namespace control;
  float ax = imu[0] / ACC_LSB_PER_G, ay = imu[1] / ACC_LSB_PER_G, az = imu[2] / ACC_LSB_PER_G;
  float magnitude = sqrtf(ax*ax+ay*ay+az*az);
  bool stable = valid && fabsf(magnitude - 1) < .2f;
  gesture.update(millis(), valid, stable && ax > .85f, stable && -ay > .94f, connected);
  if (!valid) return;
  imuAt = millis(); gravity[0] = atan2f(ax, -ay) * 57.2958f; gravity[1] = atan2f(az, -ay) * 57.2958f;
  for (int i = 0; i < 3; ++i) relative[i] += (imu[i+3] / GYRO_LSB_PER_DPS - gyroBias[i]) * dt;
}
void controlPoll() {
  using namespace control;
  if (!incoming) return;
  if (disconnected.exchange(false)) { blePending = ""; if (owner == BLE) release(); advertising = false; }
  if (gesture.advertising && !initialized) beginBle();
  if (initialized && !connected) {
    if (gesture.advertising && !advertising) {
      BLEDevice::startAdvertising(); advertising = true;
    } else if (!gesture.advertising) {
      // Stop host and controller, retaining bond storage and reinitializable memory.
      BLEDevice::deinit(false); initialized = false; server = nullptr; tx = nullptr;
      secure = false; pairUntil = 0; blePending = ""; advertising = false;
    }
  }
  if (owner != NONE && millis() - heartbeatAt > 10000) release();
  if (owner == USB && !Serial) release();
  for (int i = 0; i < 512 && Serial.available(); ++i) { uint8_t b = Serial.read(); usbFrame.feed(&b, 1, USB); }
  // Responses take priority over optional telemetry; a single sender prevents interleaved JSON frames.
  if (blePending.isEmpty()) {
    static Message message; // Keep large frames off the 8 KB Arduino loop stack.
    if (xQueueReceive(incoming, &message, 0) == pdTRUE) dispatch(message);
    else if (subscribe && owner != NONE && millis() - telemetryAt >= (owner == USB ? 100UL : 700UL)) {
      telemetryAt = millis(); Json event(cJSON_CreateObject()); add(event.value, "v", 1.0); add(event.value, "event", "telemetry");
      cJSON_AddItemToObject(event.value, "data", telemetry()); send(owner, event.value);
    }
  }
  if (!blePending.isEmpty() && connected && secure && millis() - bleSentAt >= 10) {
    bleSentAt = millis(); size_t count = min(size_t(20), blePending.length() - bleOffset);
    tx->setValue(reinterpret_cast<const uint8_t*>(blePending.c_str() + bleOffset), count); tx->notify(); bleOffset += count;
    if (bleOffset == blePending.length()) blePending = "";
  }
  if (rebootAt && int32_t(millis() - rebootAt) >= 0 && blePending.isEmpty()) ESP.restart();
}
void controlTile(uint16_t* pixels, int width, int height, int x, int y) {
  if (!control::debug) return;
  // Pre-composite the watermark into dirty tiles so local refresh never erases it.
  for (int row = 0; row < height; ++row) for (int col = 0; col < width; ++col)
    if (fbox::watermarkPixel(x + col - rotOffsetX, y + row)) pixels[row*width+col] = 0x4208;
}
void controlOverlay() {
  using namespace control;
  bool pairing = controlPairing();
  if (overlayWasShown && !pairing) redraw();
  if (pairing) {
    fbox::Surface tile{displayTile, 200, 40}; tile.clear();
    char code[24]; snprintf(code, sizeof(code), "PIN %06u", unsigned(passkey.load()));
    fbox::centered(tile, Orbitron_Bold_16, code, 27, WHITE);
    presentTile(tile, rotOffsetX+20, 53);
  }
  overlayWasShown = pairing;
  if (debug && millis() - overlayAt >= 100) {
    overlayAt = millis();
    for (int y = (240-fbox::watermarkH)/2; y < (240+fbox::watermarkH)/2+1; ++y)
      for (int x = (240-fbox::watermarkW)/2; x < (240+fbox::watermarkW)/2+1; ++x)
    if (fbox::watermarkPixel(x, y)) gfx->drawPixel(x+rotOffsetX, y, 0x4208);
  }
}
