#include <Arduino.h>
#include <NimBLEDevice.h>
#include <atomic>
#include "ble_transport.h"
#if !CONFIG_ESP32_WIFI_SW_COEXIST_ENABLE
#error "Xlightbox requires Wi-Fi/BLE software coexistence enabled in the ESP32 framework"
#endif

namespace lightble {
namespace {
struct Packet { uint32_t epoch; uint16_t size; uint8_t data[kMaxFrame]; };
QueueHandle_t inbox = nullptr;
NimBLEServer* server = nullptr;
NimBLECharacteristic* response = nullptr;
std::atomic<uint32_t> epoch{0};
std::atomic<uint16_t> handle{BLE_HS_CONN_HANDLE_NONE}, mtu{23};
std::atomic<bool> secure{false}, subscribed{false};
std::atomic<int> acknowledgment{0};
bool initialized = false, waiting = false, transmitting = false, awaitingReply = false;
uint32_t activeEpoch = 0, sentAt = 0;
Assembly incoming;
std::array<char, kMaxMessage + 1> outgoing{};
size_t outSize = 0, outOffset = 0;
uint16_t outId = 0, outSequence = 0;

void abortLink() {
  incoming.reset(); transmitting = waiting = awaitingReply = false;
  secure = false;
  const uint16_t peer = handle.load();
  if (peer != BLE_HS_CONN_HANDLE_NONE) server->disconnect(peer);
}
class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* s, NimBLEConnInfo& info) override {
    xQueueReset(inbox); // Never let stale fragments consume a new session's queue.
    secure = false; subscribed = false; mtu = 23; acknowledgment = 0;
    handle = info.getConnHandle(); ++epoch;
    s->updateConnParams(info.getConnHandle(), 24, 40, 0, 400);
    NimBLEDevice::startSecurity(info.getConnHandle());
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override {
    secure = false; subscribed = false; handle = BLE_HS_CONN_HANDLE_NONE; ++epoch;
  }
  void onMTUChange(uint16_t value, NimBLEConnInfo&) override { mtu = value; }
  void onAuthenticationComplete(NimBLEConnInfo& info) override {
    secure = info.isEncrypted();
    if (!info.isEncrypted()) server->disconnect(info.getConnHandle());
  }
} serverCallbacks;
class CommandCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* characteristic, NimBLEConnInfo& info) override {
    if (!info.isEncrypted() || !secure.load() || !subscribed.load()) {
      server->disconnect(info.getConnHandle()); return;
    }
    const auto value = characteristic->getValue();
    if (value.size() <= kHeader || value.size() > kMaxFrame) {
      server->disconnect(info.getConnHandle()); return;
    }
    Packet packet{}; packet.epoch = epoch.load(); packet.size = value.size();
    std::memcpy(packet.data, value.data(), value.size());
    if (xQueueSend(inbox, &packet, 0) != pdTRUE) server->disconnect(info.getConnHandle());
  }
} commandCallbacks;
class ResponseCallbacks : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t value) override {
    subscribed = (value & 2) != 0;
  }
  void onStatus(NimBLECharacteristic*, int code) override {
    if (code == BLE_HS_EDONE) acknowledgment = 1;
    else if (code != 0) acknowledgment = -1;
  }
} responseCallbacks;
} // namespace

bool begin() {
  inbox = xQueueCreate(12, sizeof(Packet));
  if (!inbox || !NimBLEDevice::init("Xlightbox")) return false;
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  NimBLEDevice::setSecurityAuth(true, false, true); // Bonding, Just Works, Secure Connections.
  NimBLEDevice::setMTU(247);
  NimBLEDevice::setPower(3); // dBm; Wi-Fi keeps its independently configured ceiling.
  server = NimBLEDevice::createServer();
  server->setCallbacks(&serverCallbacks, false);
  server->advertiseOnDisconnect(true);
  auto* service = server->createService(kService);
  auto* command = service->createCharacteristic(kCommand, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC, kMaxFrame);
  command->setCallbacks(&commandCallbacks);
  response = service->createCharacteristic(kResponse, NIMBLE_PROPERTY::INDICATE | NIMBLE_PROPERTY::READ_ENC, kMaxFrame);
  response->setCallbacks(&responseCallbacks);
  service->start();
  auto* advertising = NimBLEDevice::getAdvertising();
  advertising->addServiceUUID(kService);
  advertising->setName("Xlightbox");
  advertising->enableScanResponse(true);
  initialized = advertising->start();
  return initialized;
}
bool ready() { return initialized; }
bool connected() { return handle.load() != BLE_HS_CONN_HANDLE_NONE; }
bool encrypted() { return secure.load(); }

const Assembly* poll() {
  if (!initialized) return nullptr;
  const uint32_t currentEpoch = epoch.load();
  if (currentEpoch != activeEpoch) {
    activeEpoch = currentEpoch; incoming.reset();
    transmitting = waiting = awaitingReply = false; acknowledgment = 0;
  }
  if (!connected() || !secure.load()) return nullptr;
  if (transmitting) {
    if (!subscribed.load()) { abortLink(); return nullptr; }
    if (waiting) {
      const int ack = acknowledgment.exchange(0);
      if (ack < 0 || uint32_t(millis() - sentAt) >= kTimeoutMs) { abortLink(); return nullptr; }
      if (!ack) return nullptr;
      waiting = false;
      if (outOffset == outSize) transmitting = false;
    }
    if (transmitting) {
      uint8_t packet[kMaxFrame];
      const size_t n = frame(outgoing.data(), outSize, outOffset, outId, outSequence,
                             std::max<int>(23, mtu.load()) - 3, packet);
      acknowledgment = 0; waiting = true; sentAt = millis();
      // Re-check session before sending; old replies must not reach a new connection.
      if (epoch.load() != activeEpoch || !secure.load()) return nullptr;
      if (!response->indicate(packet, n, handle.load())) { abortLink(); return nullptr; }
      outOffset += n - kHeader; ++outSequence;
      return nullptr;
    }
  }
  if (awaitingReply) return nullptr;
  if (incoming.expired(millis())) { abortLink(); return nullptr; }
  Packet packet;
  while (xQueueReceive(inbox, &packet, 0) == pdTRUE) {
    if (packet.epoch != activeEpoch) continue;
    if (epoch.load() != activeEpoch || !secure.load()) return nullptr;
    const Result result = incoming.accept(packet.data, packet.size, millis());
    if (result == Result::Invalid) { abortLink(); return nullptr; }
    if (result == Result::Complete) { awaitingReply = true; return &incoming; }
  }
  return nullptr;
}
void respond(const char* json, size_t size) {
  if (epoch.load() != activeEpoch || !secure.load()) { awaitingReply = false; return; }
  if (!awaitingReply || size == 0 || size > kMaxMessage) { abortLink(); return; }
  std::memcpy(outgoing.data(), json, size);
  outId = incoming.id; outSequence = 0; outOffset = 0; outSize = size;
  awaitingReply = false; transmitting = true; waiting = false;
}
} // namespace lightble
