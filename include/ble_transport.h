#pragma once
#include "ble_protocol.h"

namespace lightble {
bool begin();
bool ready();
bool connected();
bool encrypted();
// Called only from Arduino loop. Returned request remains valid until next poll.
const Assembly* poll();
void respond(const char* json, size_t size);
} // namespace lightble
