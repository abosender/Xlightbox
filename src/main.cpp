#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include "config.h"
#include "web_page.h"
#include "light_api.h"
#include "ble_api.h"
#include "ble_transport.h"

namespace {
using LightState = light::State;
LightState state, savedState;
light::SoundCalibration calibration;
constexpr const char *kCalibrationKey = "sound_cal";
static_assert(config::kLedCount == light::kCount, "Model and hardware LED counts must match");
Adafruit_NeoPixel pixels(config::kLedCount, config::kLedPin, NEO_GRB + NEO_KHZ800);
Preferences preferences;
DNSServer dns;
WebServer server(80);
const IPAddress apIp(192, 168, 4, 1), netmask(255, 255, 255, 0);
bool storageReady = false, storageOk = false, networkReady = false;
bool dirty = false, resetArmed = false, buttonDown = false, hasSavedState = false;
bool autoSaveEnabled = true;
bool readApiBody(JsonDocument &document, bool optional = false);
uint32_t revision = 0, effectPhaseMs = 0, effectTick = 0, lastFrame = 0;
uint32_t changedAt = 0, lastSaveAttempt = 0, lastNetworkAttempt = 0, buttonAt = 0;

void renderLight() {
  const uint32_t phase = state.effect == light::Effect::Sound
      ? uint32_t(millis() - state.soundStartedMs) : effectPhaseMs;
  for (size_t i = 0; i < light::kCount; ++i) {
    const light::Color c = light::outputColor(state, i, config::kMaxOutput, phase);
    pixels.setPixelColor(i, pixels.Color(c.r, c.g, c.b));
  }
  pixels.show();
}
void markChanged() {
  dirty = !hasSavedState || !light::equal(state, savedState);
  changedAt = millis();
  renderLight();
}
void applyState(const LightState &next, light::SavePolicy policy) {
  autoSaveEnabled = policy != light::SavePolicy::None;
  if (!light::equal(next, state)) {
    if (next.effect != state.effect || (!state.on && next.on)) {
      effectPhaseMs = 0;
      effectTick = millis();
    }
    state = next;
    if (next.effect == light::Effect::Sound) state.soundStartedMs = millis();
    ++revision;
    markChanged();
  }
}
void animateLight() {
  const uint32_t now = millis();
  const uint32_t elapsed = now - effectTick;
  effectTick = now;
  if (!state.on || state.effect == light::Effect::Static) return;
  if (state.effect != light::Effect::Sound)
    effectPhaseMs = light::advancePhase(effectPhaseMs, elapsed, state.periodMs);
  if (uint32_t(now - lastFrame) < 20) return;
  lastFrame = now;
  renderLight(); // No Flash writes; no blocking animation delays.
}
bool saveState() {
  lastSaveAttempt = millis();
  if (!storageReady) return false;
  if (hasSavedState && light::equal(state, savedState)) { dirty = false; storageOk = true; return true; }
  const light::Record value = light::encode(state);
  storageOk = preferences.putBytes("state_v2", value.data(), value.size()) == value.size();
  if (storageOk) { savedState = state; hasSavedState = true; dirty = false; }
  return storageOk;
}
bool saveCalibration(const light::SoundCalibration &value) {
  if (!storageReady) return false;
  const light::CalibrationRecord record = light::encodeCalibration(value);
  return preferences.putBytes(kCalibrationKey, record.data(), record.size()) == record.size();
}
void noCache() {
  server.sendHeader("Cache-Control", "no-store, max-age=0");
  server.sendHeader("X-Content-Type-Options", "nosniff");
}
void sendState(int code = 200) {
  char response[300];
  snprintf(response, sizeof(response),
           "{\"color\":\"#%02X%02X%02X\",\"brightness\":%u,\"on\":%s,"
           "\"saved\":%s,\"storageOk\":%s,\"maxOutput\":%u,\"advanced\":%s,\"savePolicy\":\"%s\"}",
           state.colors[0].r, state.colors[0].g, state.colors[0].b, state.brightness, state.on ? "true" : "false",
           (!dirty && storageOk) ? "true" : "false", storageOk ? "true" : "false",
           config::kMaxOutput, (!light::uniform(state) || state.effect != light::Effect::Static) ? "true" : "false",
           autoSaveEnabled ? "auto" : "none");
  noCache();
  server.send(code, "application/json", response);
}
void badRequest(const char *message) {
  noCache();
  server.send(400, "application/json", String("{\"error\":\"") + message + "\"}");
}
bool parseBrightness(const String &text, uint8_t &value) {
  if (text.length() == 0 || text.length() > 3) return false;
  unsigned result = 0;
  for (size_t i = 0; i < text.length(); ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
    result = result * 10 + text[i] - '0';
  }
  if (result > 100) return false;
  value = result;
  return true;
}
void updateLight() {
  if (!server.hasArg("color") || !server.hasArg("brightness") || !server.hasArg("on")) {
    badRequest("Required: color, brightness, on"); return;
  }
  LightState next = state;
  const String color = server.arg("color");
  light::Color rgb;
  if (color.length() != 7 || !light::parseColor(color.c_str(), rgb)) { badRequest("Invalid color"); return; }
  next.colors.fill(rgb);
  next.effect = light::Effect::Static; // Legacy UI explicitly takes over as solid color.
  if (!parseBrightness(server.arg("brightness"), next.brightness)) {
    badRequest("Brightness must be 0..100"); return;
  }
  const String on = server.arg("on"), save = server.arg("save");
  if (on != "0" && on != "1") { badRequest("On must be 0 or 1"); return; }
  if (server.hasArg("save") && save != "0" && save != "1") {
    badRequest("Save must be 0 or 1"); return;
  }
  next.on = on == "1";
  applyState(next, light::SavePolicy::Auto);
  if (save == "1" && !saveState()) { sendState(503); return; }
  sendState();
}
void sendJson(JsonDocument &document, int code = 200) {
  String body;
  serializeJson(document, body);
  noCache();
  server.send(code, "application/json", body);
}
void apiError(int code, const char *name, const char *message, bool applied = false) {
  StaticJsonDocument<384> document;
  JsonObject error = document.createNestedObject("error");
  error["code"] = name; error["message"] = message;
  document["applied"] = applied;
  sendJson(document, code);
}
void fillState(JsonObject document, int code = 200) {
  document["apiVersion"] = 1; document["revision"] = revision;
  document["on"] = state.on; document["brightness"] = state.brightness;
  document["ledCount"] = light::kCount;
  JsonArray palette = document.createNestedArray("pixels");
  for (size_t i = 0; i < light::kCount; ++i) {
    JsonObject pixel = palette.createNestedObject();
    char color[8];
    snprintf(color, sizeof(color), "#%02X%02X%02X", state.colors[i].r, state.colors[i].g, state.colors[i].b);
    pixel["index"] = i; pixel["color"] = color;
  }
  JsonObject effect = document.createNestedObject("effect");
  effect["type"] = state.effect == light::Effect::Sound ? "sound" :
                   (state.effect == light::Effect::Breathe ? "breathe" :
                    (state.effect == light::Effect::Flow ? "flow" : "static"));
  effect["periodMs"] = state.periodMs;
  effect["minPercent"] = state.minPercent; effect["maxPercent"] = state.maxPercent;
  effect["tail"] = state.tail; effect["curve"] = light::curveName(state.curve);
  effect["gamma"] = light::tailGamma(state);
  if (state.effect == light::Effect::Sound) {
    // Levels are transient and can be hundreds of entries; summarize the count.
    effect["frameMs"] = state.soundFrameMs;
    effect["startDelayMs"] = state.soundStartDelayMs;
    effect["levelCount"] = state.soundCount;
  }
  document["saved"] = !dirty && storageOk; document["storageOk"] = storageOk;
  document["savePolicy"] = autoSaveEnabled ? "auto" : "none";
  document["maxOutput"] = config::kMaxOutput;
  document["applied"] = true;
  if (code == 503) {
    JsonObject error = document.createNestedObject("error");
    error["code"] = "storage_failed";
    error["message"] = "Light applied but Flash save failed";
  }
}
void fillInfo(JsonObject document) {
  document["apiVersion"] = 1; document["firmwareVersion"] = "2.3.0";
  document["device"] = "Xlightbox"; document["deviceId"] = WiFi.softAPmacAddress();
  document["ledCount"] = light::kCount; document["maxOutput"] = config::kMaxOutput;
  document["maxRequestBytes"] = 2048; document["autoSaveMs"] = config::kAutoSaveMs;
  JsonArray effects = document.createNestedArray("effects");
  effects.add("static"); effects.add("breathe"); effects.add("flow"); effects.add("sound");
  JsonObject breathing = document.createNestedObject("breathe");
  breathing["minPeriodMs"] = light::kMinPeriod; breathing["maxPeriodMs"] = light::kMaxPeriod;
  breathing["synchronized"] = true;
  JsonObject flow = document.createNestedObject("flow");
  flow["minPeriodMs"] = light::kMinPeriod; flow["maxPeriodMs"] = light::kMaxPeriod;
  flow["maxTail"] = light::kCount;
  JsonObject gamma = flow.createNestedObject("gamma");
  gamma["min"] = light::kMinTailGamma; gamma["max"] = light::kMaxTailGamma;
  gamma["default"] = light::kDefaultGammaQ / 50.0;
  JsonObject sound = document.createNestedObject("sound");
  sound["minFrameMs"] = light::kMinSoundFrameMs; sound["maxFrameMs"] = light::kMaxSoundFrameMs;
  sound["defaultFrameMs"] = light::kDefaultSoundFrameMs;
  sound["maxLevels"] = light::kMaxSoundLevels;
  sound["maxStartDelayMs"] = light::kMaxSoundStartDelayMs;
  sound["persistent"] = false;
  JsonObject soundCal = sound.createNestedObject("calibration");
  soundCal["dynamics"] = calibration.dynamics;
  soundCal["releaseMs"] = calibration.releaseMs;
  soundCal["calibrated"] = calibration.calibrated;
  JsonArray curves = document.createNestedArray("curves");
  curves.add("linear"); curves.add("easeIn"); curves.add("easeOut");
  curves.add("easeInOut"); curves.add("cosine");
  JsonArray transports = document.createNestedArray("transports");
  transports.add("wifi"); transports.add("ble");
  JsonObject ble = document.createNestedObject("ble");
  ble["protocolVersion"] = 1; ble["serviceUuid"] = lightble::kService;
  ble["maxMessageBytes"] = lightble::kMaxMessage; ble["maxFrameBytes"] = lightble::kMaxFrame;
  ble["encrypted"] = true; ble["maxConnections"] = 1; ble["ready"] = lightble::ready();
}
void apiState(int code = 200) {
  DynamicJsonDocument document(3072);
  fillState(document.to<JsonObject>(), code);
  sendJson(document, code);
}
void apiInfo() {
  DynamicJsonDocument document(2048);
  fillInfo(document.to<JsonObject>());
  sendJson(document);
}
void fillCalibration(JsonObject document) {
  document["apiVersion"] = 1;
  document["dynamics"] = calibration.dynamics;
  document["releaseMs"] = calibration.releaseMs;
  document["calibrated"] = calibration.calibrated;
}
void apiCalibration() {
  StaticJsonDocument<192> document;
  fillCalibration(document.to<JsonObject>());
  sendJson(document);
}
void updateCalibration() {
  if (server.header("Content-Length").toInt() == 0) {
    apiError(400, "invalid_argument", "body must contain at least one field");
    return;
  }
  DynamicJsonDocument document(512);
  if (!readApiBody(document)) return;
  light::SoundCalibration next;
  const char *error = light::parseCalibration(document.as<JsonVariantConst>(), calibration, next);
  if (error) { apiError(400, "invalid_argument", error); return; }
  if (!saveCalibration(next)) {
    apiError(503, "storage_failed", "Calibration not saved: Flash write failed");
    return;
  }
  calibration = next;
  apiCalibration();
}
void processBle() {
  const lightble::Assembly* request = lightble::poll();
  if (!request) return;
  DynamicJsonDocument input(12288), output(4096);
  JsonObject body = output.createNestedObject("body");
  int status = 200;
  const char* error = light::parseBody(request->data.data(), request->size, input);
  const char* errorCode = "invalid_json";
  lightble::Operation op;
  if (!error) { errorCode = "invalid_argument"; error = lightble::operation(input.as<JsonVariantConst>(), op); }
  if (!error) {
    if (op == lightble::Operation::Info) fillInfo(body);
    else if (op == lightble::Operation::Get) fillState(body);
    else if (op == lightble::Operation::Save) {
      autoSaveEnabled = true; status = saveState() ? 200 : 503; fillState(body, status);
    } else {
      LightState next;
      light::SavePolicy policy;
      error = light::parseUpdate(input["state"].as<JsonVariantConst>(), state, next, policy);
      if (!error) {
        applyState(next, policy);
        if (policy == light::SavePolicy::Now && !saveState()) status = 503;
        fillState(body, status);
      }
    }
  }
  if (error) {
    status = 400;
    JsonObject detail = body.createNestedObject("error");
    detail["code"] = errorCode; detail["message"] = error; body["applied"] = false;
  }
  output["status"] = status;
  String serialized; serializeJson(output, serialized);
  lightble::respond(serialized.c_str(), serialized.length());
}
bool readApiBody(JsonDocument &document, bool optional) {
  const String body = server.arg("plain");
  if (!server.header("Transfer-Encoding").isEmpty()) {
    apiError(400, "invalid_argument", "Use Content-Length; chunked requests are unsupported"); return false;
  }
  const long length = server.header("Content-Length").toInt();
  if (optional && length == 0 && server.args() == 0) { document.to<JsonObject>(); return true; }
  String type = server.header("Content-Type");
  const int semicolon = type.indexOf(';');
  if (semicolon >= 0) type = type.substring(0, semicolon);
  type.trim();
  if (!type.equalsIgnoreCase("application/json")) {
    apiError(415, "unsupported_media_type", "Use Content-Type: application/json"); return false;
  }
  if (body.length() > 2048) {
    apiError(413, "payload_too_large", "JSON body exceeds 2048 bytes"); return false;
  }
  if (length != long(body.length()) || server.args() != 1 || !server.hasArg("plain")) {
    apiError(400, "invalid_argument", "Send a JSON body with Content-Length and no query parameters"); return false;
  }
  const char *error = light::parseBody(body.c_str(), body.length(), document);
  if (error) { apiError(400, "invalid_json", error); return false; }
  return true;
}
void apiUpdate() {
  // 500 sound levels need ~8KB of ArduinoJson slots on 32-bit even though the
  // request body itself is capped at 2048 bytes.
  DynamicJsonDocument document(12288);
  if (!readApiBody(document)) return;
  LightState next;
  light::SavePolicy policy;
  const char *error = light::parseUpdate(document.as<JsonVariantConst>(), state, next, policy);
  if (error) { apiError(400, "invalid_argument", error); return; }
  applyState(next, policy);
  if (policy == light::SavePolicy::Now && !saveState()) { apiState(503); return; }
  apiState();
}
void apiSave() {
  DynamicJsonDocument document(3072);
  if (!readApiBody(document, true)) return;
  if (!document.is<JsonObject>() || document.size() != 0) {
    apiError(400, "invalid_argument", "Save accepts only an empty object or empty body"); return;
  }
  autoSaveEnabled = true;
  apiState(saveState() ? 200 : 503);
}
void wrongMethod(const char *allowed) {
  server.sendHeader("Allow", allowed);
  apiError(405, "method_not_allowed", "HTTP method is not supported on this resource");
}
void portalRedirect() {
  noCache();
  server.sendHeader("Location", "http://192.168.4.1/");
  server.send(302, "text/plain", "Open http://192.168.4.1/");
}
void configureRoutes() {
  const char *headers[] = {"Content-Type", "Content-Length", "Transfer-Encoding"};
  server.collectHeaders(headers, 3);
  server.on("/", HTTP_GET, []() {
    noCache();
    server.send_P(200, "text/html; charset=utf-8", kIndexHtml);
  });
  server.on("/api/state", HTTP_GET, []() { sendState(); });
  server.on("/api/light", HTTP_POST, updateLight);
  server.on("/api/v1/info", HTTP_ANY, []() {
    if (server.method() == HTTP_GET) apiInfo(); else wrongMethod("GET");
  });
  server.on("/api/v1/state", HTTP_ANY, []() {
    if (server.method() == HTTP_GET) apiState();
    else if (server.method() == HTTP_POST) apiUpdate();
    else wrongMethod("GET, POST");
  });
  server.on("/api/v1/save", HTTP_ANY, []() {
    if (server.method() == HTTP_POST) apiSave(); else wrongMethod("POST");
  });
  server.on("/api/v1/calibration", HTTP_ANY, []() {
    if (server.method() == HTTP_GET) apiCalibration();
    else if (server.method() == HTTP_POST) updateCalibration();
    else wrongMethod("GET, POST");
  });
  server.on("/favicon.ico", HTTP_GET, []() { server.send(204); });
  // Return a redirect, NOT the OS's internet-success response.
  const char *probes[] = {"/generate_204", "/gen_204", "/hotspot-detect.html",
      "/library/test/success.html", "/success.html", "/connecttest.txt",
      "/ncsi.txt", "/redirect", "/canonical.html"};
  for (const char *path : probes) server.on(path, HTTP_GET, portalRedirect);
  server.onNotFound([]() {
    if (server.uri().startsWith("/api/v1/")) {
      apiError(404, "not_found", "API resource not found");
    } else if (server.uri().startsWith("/api/")) {
      noCache(); server.send(404, "application/json", "{\"error\":\"Not found or wrong method\"}");
    } else { portalRedirect(); }
  });
}
void startNetwork() {
  lastNetworkAttempt = millis();
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_AP);
  if (!WiFi.softAPConfig(apIp, apIp, netmask) ||
      !WiFi.softAP(config::kSsid, config::kPassword, 6, false, 4)) {
    Serial.println("AP start failed; retrying in 5 seconds"); return;
  }
  const esp_err_t powerResult = esp_wifi_set_max_tx_power(config::kWifiTxPowerQuarterDbm);
  if (powerResult != ESP_OK) {
    Serial.printf("Wi-Fi TX power configuration failed: %d\n", int(powerResult));
  }
  dns.setTTL(60);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  if (!dns.start(53, "*", apIp)) {
    Serial.println("DNS start failed; retrying in 5 seconds"); return;
  }
  server.begin();
  networkReady = true;
  Serial.println("Xlightbox ready: http://192.168.4.1/");
}
void checkResetButton() {
  const bool pressed = digitalRead(config::kResetPin) == LOW;
  if (!pressed) { resetArmed = true; buttonDown = false; return; }
  if (!resetArmed) return;
  if (!buttonDown) { buttonAt = millis(); buttonDown = true; }
  if (uint32_t(millis() - buttonAt) >= config::kResetHoldMs) {
    applyState(LightState{}, light::SavePolicy::Now);
    saveState();
    resetArmed = false;
    Serial.println("Light restored to warm default");
  }
}
void checkSerialStatus() {
  // Read-only USB diagnostic. Available after startup; never prints credentials.
  if (!Serial.available() || Serial.read() != '?') return;
  char response[360];
  snprintf(response, sizeof(response),
           "{\"device\":\"Xlightbox\",\"uptimeMs\":%lu,\"apReady\":%s,"
           "\"clients\":%u,\"color\":\"#%02X%02X%02X\",\"brightness\":%u,"
           "\"on\":%s,\"saved\":%s,\"storageOk\":%s,\"freeHeap\":%u}",
           static_cast<unsigned long>(millis()), networkReady ? "true" : "false",
           WiFi.softAPgetStationNum(), state.colors[0].r, state.colors[0].g, state.colors[0].b, state.brightness,
           state.on ? "true" : "false", (!dirty && storageOk) ? "true" : "false",
           storageOk ? "true" : "false", ESP.getFreeHeap());
  Serial.println(response);
  wifi_config_t apConfig = {};
  const esp_err_t configResult = esp_wifi_get_config(WIFI_IF_AP, &apConfig);
  int8_t txPower = 0;
  const esp_err_t powerResult = esp_wifi_get_max_tx_power(&txPower);
  const String apName = WiFi.softAPSSID();
  const String apAddress = WiFi.softAPIP().toString();
  const String apMac = WiFi.softAPmacAddress();
  snprintf(response, sizeof(response),
           "{\"wifiMode\":%d,\"apConfigResult\":%d,\"ssidMatches\":%s,"
           "\"channel\":%u,\"hidden\":%u,\"authMode\":%u,\"beaconMs\":%u,"
           "\"txPowerResult\":%d,\"txPowerQuarterDbm\":%d,\"ip\":\"%s\",\"apMac\":\"%s\"}",
           int(WiFi.getMode()), int(configResult), apName == config::kSsid ? "true" : "false",
           apConfig.ap.channel, apConfig.ap.ssid_hidden, apConfig.ap.authmode,
           apConfig.ap.beacon_interval, int(powerResult), int(txPower),
           apAddress.c_str(), apMac.c_str());
  Serial.println(response);
  Serial.printf("{\"firmwareVersion\":\"2.3.0\",\"bleReady\":%s,\"bleConnected\":%s,\"bleEncrypted\":%s}\n",
                lightble::ready() ? "true" : "false", lightble::connected() ? "true" : "false",
                lightble::encrypted() ? "true" : "false");
}
} // namespace

void setup() {
  Serial.begin(115200); // Never wait for a USB serial connection.
  pinMode(config::kResetPin, INPUT_PULLUP);
  pinMode(config::kLedPin, OUTPUT);
  digitalWrite(config::kLedPin, LOW);
  pixels.begin();
  storageReady = preferences.begin("xlightbox", false);
  storageOk = storageReady;
  if (storageReady) {
    if (preferences.isKey("state_v2")) {
      const size_t length = preferences.getBytesLength("state_v2");
      uint8_t stored[light::kRecordSize]{};
      if ((length == light::kRecordSize || length == light::kRecordSizeV3 ||
           length == light::kRecordSizeV2) &&
          preferences.getBytes("state_v2", stored, length) == length &&
          light::decode(stored, length, state)) {
        savedState = state; hasSavedState = true;
      }
    } else {
      light::decodeLegacy(preferences.getULong64("state", 0), state);
    }
    const size_t calibrationLength = preferences.getBytesLength(kCalibrationKey);
    uint8_t calibrationBytes[light::kCalibrationSize]{};
    light::SoundCalibration storedCalibration;
    if (calibrationLength == light::kCalibrationSize &&
        preferences.getBytes(kCalibrationKey, calibrationBytes, calibrationLength) == calibrationLength &&
        light::decodeCalibration(calibrationBytes, calibrationLength, storedCalibration)) {
      calibration = storedCalibration;
    }
  }
  effectTick = millis();
  markChanged(); // Restore the LEDs BEFORE starting Wi-Fi.
  configureRoutes();
  WiFi.persistent(false);
  startNetwork();
  if (!lightble::begin()) Serial.println("BLE initialization failed; Wi-Fi remains available");
}
void loop() {
  animateLight();
  processBle();
  if (networkReady) { dns.processNextRequest(); server.handleClient(); }
  else if (uint32_t(millis() - lastNetworkAttempt) >= 5000) startNetwork();
  checkResetButton();
  checkSerialStatus();
  const uint32_t now = millis();
  if (dirty && autoSaveEnabled && uint32_t(now - changedAt) >= config::kAutoSaveMs &&
      uint32_t(now - lastSaveAttempt) >= config::kAutoSaveMs) saveState();
  delay(2);
}
