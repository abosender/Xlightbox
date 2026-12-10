#pragma once
#include "light_api.h"

namespace lightble {
enum class Operation { Info, Get, Set, Save };
inline const char* operation(JsonVariantConst root, Operation& op) {
  if (!root.is<JsonObjectConst>()) return "BLE request must be an object";
  const auto object = root.as<JsonObjectConst>();
  if (light::stringIs(object["op"], "info")) op = Operation::Info;
  else if (light::stringIs(object["op"], "get")) op = Operation::Get;
  else if (light::stringIs(object["op"], "set")) op = Operation::Set;
  else if (light::stringIs(object["op"], "save")) op = Operation::Save;
  else return "op must be info, get, set or save";
  for (JsonPairConst pair : object) {
    if (std::strcmp(pair.key().c_str(), "op") &&
        (op != Operation::Set || std::strcmp(pair.key().c_str(), "state")))
      return "unknown BLE request field";
  }
  if (op == Operation::Set && !object["state"].is<JsonObjectConst>()) return "set requires a state object";
  return nullptr;
}
} // namespace lightble
