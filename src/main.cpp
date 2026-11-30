#include <Arduino.h>
#include <Adafruit_NeoPixel.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include "config.h"
#include "web_page.h"

namespace {
struct LightState {
  uint8_t r = 255, g = 170, b = 70, brightness = 40;
  bool on = true;
};
LightState state;
Adafruit_NeoPixel pixels(config::kLedCount, config::kLedPin, NEO_GRB + NEO_KHZ800);
Preferences preferences;
DNSServer dns;
WebServer server(80);
const IPAddress apIp(192, 168, 4, 1), netmask(255, 255, 255, 0);
bool storageReady = false, storageOk = false, networkReady = false;
bool dirty = false, resetArmed = false, buttonDown = false;
uint64_t savedValue = 0;
uint32_t changedAt = 0, lastSaveAttempt = 0, lastNetworkAttempt = 0, buttonAt = 0;

// One NVS scalar = atomic state update. Top 16 bits are format magic/version.
uint64_t encode(const LightState &s) {
  return (uint64_t(0x5841) << 48) | (uint64_t(s.on) << 32) |
         (uint64_t(s.brightness) << 24) | (uint64_t(s.r) << 16) |
         (uint64_t(s.g) << 8) | s.b;
}
bool decode(uint64_t value, LightState &out) {
  if ((value >> 48) != 0x5841 || ((value >> 33) & 0x7fff) != 0 ||
      ((value >> 24) & 0xff) > 100) return false;
  out.r = uint8_t(value >> 16); out.g = uint8_t(value >> 8); out.b = uint8_t(value);
  out.brightness = uint8_t(value >> 24); out.on = bool((value >> 32) & 1);
  return true;
}
void renderLight() {
  const uint32_t level = state.on ? uint32_t(state.brightness) * config::kMaxOutput : 0;
  auto scale = [level](uint8_t c) -> uint8_t {
    return (uint32_t(c) * level + 12750) / 25500;
  };
  pixels.fill(pixels.Color(scale(state.r), scale(state.g), scale(state.b)));
  pixels.show();
}
void markChanged() {
  dirty = encode(state) != savedValue;
  changedAt = millis();
  renderLight();
}
bool saveState() {
  lastSaveAttempt = millis();
  if (!storageReady) return false;
  const uint64_t value = encode(state);
  if (value == savedValue) { dirty = false; storageOk = true; return true; }
  storageOk = preferences.putULong64("state", value) == sizeof(value);
  if (storageOk) { savedValue = value; dirty = false; }
  return storageOk;
}
void noCache() {
  server.sendHeader("Cache-Control", "no-store, max-age=0");
  server.sendHeader("X-Content-Type-Options", "nosniff");
}
void sendState(int code = 200) {
  char response[220];
  snprintf(response, sizeof(response),
           "{\"color\":\"#%02X%02X%02X\",\"brightness\":%u,\"on\":%s,"
           "\"saved\":%s,\"storageOk\":%s,\"maxOutput\":%u}",
           state.r, state.g, state.b, state.brightness, state.on ? "true" : "false",
           (!dirty && storageOk) ? "true" : "false", storageOk ? "true" : "false",
           config::kMaxOutput);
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
int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
void updateLight() {
  if (!server.hasArg("color") || !server.hasArg("brightness") || !server.hasArg("on")) {
    badRequest("Required: color, brightness, on"); return;
  }
  LightState next = state;
  const String color = server.arg("color");
  if (color.length() != 7 || color[0] != '#') { badRequest("Invalid color"); return; }
  uint32_t rgb = 0;
  for (int i = 1; i < 7; ++i) {
    const int digit = hexDigit(color[i]);
    if (digit < 0) { badRequest("Invalid color"); return; }
    rgb = (rgb << 4) | digit;
  }
  next.r = rgb >> 16; next.g = rgb >> 8; next.b = rgb;
  if (!parseBrightness(server.arg("brightness"), next.brightness)) {
    badRequest("Brightness must be 0..100"); return;
  }
  const String on = server.arg("on"), save = server.arg("save");
  if (on != "0" && on != "1") { badRequest("On must be 0 or 1"); return; }
  if (server.hasArg("save") && save != "0" && save != "1") {
    badRequest("Save must be 0 or 1"); return;
  }
  next.on = on == "1";
  if (encode(next) != encode(state)) { state = next; markChanged(); }
  if (save == "1" && !saveState()) { sendState(503); return; }
  sendState();
}
void portalRedirect() {
  noCache();
  server.sendHeader("Location", "http://192.168.4.1/");
  server.send(302, "text/plain", "Open http://192.168.4.1/");
}
void configureRoutes() {
  server.on("/", HTTP_GET, []() {
    noCache();
    server.send_P(200, "text/html; charset=utf-8", kIndexHtml);
  });
  server.on("/api/state", HTTP_GET, []() { sendState(); });
  server.on("/api/light", HTTP_POST, updateLight);
  server.on("/favicon.ico", HTTP_GET, []() { server.send(204); });
  // Return a redirect, NOT the OS's internet-success response.
  const char *probes[] = {"/generate_204", "/gen_204", "/hotspot-detect.html",
      "/library/test/success.html", "/success.html", "/connecttest.txt",
      "/ncsi.txt", "/redirect", "/canonical.html"};
  for (const char *path : probes) server.on(path, HTTP_GET, portalRedirect);
  server.onNotFound([]() {
    if (server.uri().startsWith("/api/")) {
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
    state = LightState{};
    markChanged(); saveState();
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
           WiFi.softAPgetStationNum(), state.r, state.g, state.b, state.brightness,
           state.on ? "true" : "false", (!dirty && storageOk) ? "true" : "false",
           storageOk ? "true" : "false", ESP.getFreeHeap());
  Serial.println(response);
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
    const uint64_t stored = preferences.getULong64("state", 0);
    if (decode(stored, state)) savedValue = stored;
  }
  markChanged(); // Restore the LEDs BEFORE starting Wi-Fi.
  configureRoutes();
  WiFi.persistent(false);
  startNetwork();
}
void loop() {
  if (networkReady) { dns.processNextRequest(); server.handleClient(); }
  else if (uint32_t(millis() - lastNetworkAttempt) >= 5000) startNetwork();
  checkResetButton();
  checkSerialStatus();
  const uint32_t now = millis();
  if (dirty && uint32_t(now - changedAt) >= config::kAutoSaveMs &&
      uint32_t(now - lastSaveAttempt) >= config::kAutoSaveMs) saveState();
  delay(2);
}
