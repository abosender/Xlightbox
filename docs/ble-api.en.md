# BLE API v1 (firmware 2.1.0 and later; customer build 2.2.3)

The ESP32-C3 starts the `Xlightbox` Wi-Fi AP and a BLE peripheral at the same time. The hardware wiring is unchanged and no additional Bluetooth module is needed. BLE can control the device on its own while the phone is not connected to the device Wi-Fi, and can also be used at the same time as Wi-Fi controllers.

## Service and security

| Item | Value |
|---|---|
| Advertising name | `Xlightbox`; the complete name may be in the scan response |
| Service UUID | `67d4c100-8c7a-4b75-9f55-23d61482a001` |
| Command characteristic | `67d4c101-8c7a-4b75-9f55-23d61482a001`, Write with response, encryption required |
| Response characteristic | `67d4c102-8c7a-4b75-9f55-23d61482a001`, Indicate, sent only to encrypted connections |
| Response CCCD | `00002902-0000-1000-8000-00805f9b34fb`, write `02 00` |
| Connections | At most 1 BLE central; Wi-Fi is still at most 4 |

The app scans by service UUID and cannot decide based on the name alone. Distinguish multiple devices with `info.deviceId` (the Wi-Fi AP MAC); the BLE address does not necessarily equal this ID.

As confirmed for this version, system pairing, bonding, and Just Works encryption are used; BLE does not enter the Wi-Fi password. The first connection accepts the system pairing prompt, and afterwards the stored key is used. There is no screen / pairing-code verification, so there is no MITM identity verification, and there is also no new-phone whitelist or physical-button restriction; nearby devices can attempt to pair. If pairing is rejected or encryption fails, control is not possible. Holding BOOT for three seconds still only resets the lighting and does not delete the bond.

The implementation uses a fixed [NimBLE-Arduino 2.3.6](https://github.com/h2zero/NimBLE-Arduino/tree/2.3.6), whose [server example](https://github.com/h2zero/NimBLE-Arduino/blob/2.3.6/examples/NimBLE_Server/NimBLE_Server.ino) explains encrypted characteristics and callbacks. The firmware additionally checks the encryption state and the indication subscription before accepting commands.

## Call flow

1. Obtain the Android Bluetooth permissions, enable Bluetooth, scan by UUID, and select the device.
2. GATT connect → wait for system pairing / bond → discover services.
3. Prefer to request MTU 517 (older clients may request only 247); use the actual value reported by the callback. If it is not negotiated, assume MTU 23.
4. Call `setCharacteristicNotification(response, true)`, then write the CCCD as `02 00`, and wait for the descriptor write to succeed.
5. Send `info` and `get`, then send `set` or `save`. Use Write with response for every fragment and wait for the callback; the complete response must be fully received before the next request can start.
6. When idle, `get` every 1 to 2 seconds to sync Wi-Fi updates; there is no active state push, and breathing is not transmitted frame by frame.

Android: [BLE client](../examples/android/XlightboxBleClient.kt), [codec](../examples/android/XlightboxBleProtocol.kt), [integration guide](android-ble.md). Integration source code is provided, not a complete APK.

## JSON API

First encode the UTF-8 JSON into the GATT frames of the next section; raw JSON cannot be written directly. The complete JSON (including the envelope) is at most 4096 bytes (`kMaxMessage=4096`, `info.ble.maxMessageBytes`); a complete 72-pixel state measured about 2.5 KB (2,525 bytes for a get reply), so it still fits.

| BLE request | Corresponding Wi-Fi API | Response body |
|---|---|---|
| `{"op":"info"}` | `GET /api/v1/info` | Version, deviceId, capabilities, transports, BLE spec |
| `{"op":"get"}` | `GET /api/v1/state` | Complete lighting and saved state |
| `{"op":"set","state":{...}}` | `POST /api/v1/state` | Complete state after applying |
| `{"op":"save"}` | `POST /api/v1/save` | Complete state after saving immediately |

`state` follows the Update schema of the [HTTP API](api.md). `op` is case-sensitive; unknown fields are rejected. `info/get/save` do not accept an extra state. A complete set is applied only after validation succeeds; it does not change only the first few pixels.

**72 pixels each with a different color, synchronized 4-second breathing, and saved (measured: 2,362 bytes, 5 frames at MTU 517):**

```json
{
  "op": "set",
  "state": {
    "on": true,
    "brightness": 60,
    "pixels": [
      {"index":0,"color":"#FF0000"},
      {"index":1,"color":"#FF4000"},
      {"index":2,"color":"#FF8000"},
      {"index":3,"color":"#FFBF00"},
      {"index":4,"color":"#FFFF00"},
      {"index":5,"color":"#BFFF00"},
      {"index":6,"color":"#80FF00"},
      {"index":7,"color":"#40FF00"},
      {"index":8,"color":"#00FF00"},
      {"index":9,"color":"#00FF40"},
      {"index":10,"color":"#00FF80"},
      {"index":11,"color":"#00FFBF"},
      {"index":12,"color":"#00FFFF"},
      {"index":13,"color":"#00BFFF"},
      {"index":14,"color":"#0080FF"},
      {"index":15,"color":"#0040FF"},
      {"index":16,"color":"#0000FF"},
      {"index":17,"color":"#4000FF"},
      {"index":18,"color":"#8000FF"},
      {"index":19,"color":"#BF00FF"},
      {"index":20,"color":"#FF00FF"},
      {"index":21,"color":"#FF00BF"},
      {"index":22,"color":"#FF0080"},
      {"index":23,"color":"#FF0040"},
      {"index":24,"color":"#FF0000"},
      {"index":25,"color":"#FF4000"},
      {"index":26,"color":"#FF8000"},
      {"index":27,"color":"#FFBF00"},
      {"index":28,"color":"#FFFF00"},
      {"index":29,"color":"#BFFF00"},
      {"index":30,"color":"#80FF00"},
      {"index":31,"color":"#40FF00"},
      {"index":32,"color":"#00FF00"},
      {"index":33,"color":"#00FF40"},
      {"index":34,"color":"#00FF80"},
      {"index":35,"color":"#00FFBF"},
      {"index":36,"color":"#00FFFF"},
      {"index":37,"color":"#00BFFF"},
      {"index":38,"color":"#0080FF"},
      {"index":39,"color":"#0040FF"},
      {"index":40,"color":"#0000FF"},
      {"index":41,"color":"#4000FF"},
      {"index":42,"color":"#8000FF"},
      {"index":43,"color":"#BF00FF"},
      {"index":44,"color":"#FF00FF"},
      {"index":45,"color":"#FF00BF"},
      {"index":46,"color":"#FF0080"},
      {"index":47,"color":"#FF0040"},
      {"index":48,"color":"#FF0000"},
      {"index":49,"color":"#FF4000"},
      {"index":50,"color":"#FF8000"},
      {"index":51,"color":"#FFBF00"},
      {"index":52,"color":"#FFFF00"},
      {"index":53,"color":"#BFFF00"},
      {"index":54,"color":"#80FF00"},
      {"index":55,"color":"#40FF00"},
      {"index":56,"color":"#00FF00"},
      {"index":57,"color":"#00FF40"},
      {"index":58,"color":"#00FF80"},
      {"index":59,"color":"#00FFBF"},
      {"index":60,"color":"#00FFFF"},
      {"index":61,"color":"#00BFFF"},
      {"index":62,"color":"#0080FF"},
      {"index":63,"color":"#0040FF"},
      {"index":64,"color":"#0000FF"},
      {"index":65,"color":"#4000FF"},
      {"index":66,"color":"#8000FF"},
      {"index":67,"color":"#BF00FF"},
      {"index":68,"color":"#FF00FF"},
      {"index":69,"color":"#FF00BF"},
      {"index":70,"color":"#FF0080"},
      {"index":71,"color":"#FF0040"}
    ],
    "effect": {"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100},
    "save": "now"
  }
}
```

Each pixel's RGB is independent, and the breathing period / brightness range is shared; a different frequency or phase per pixel is not supported. The period is 500-60000ms, and brightness and dimming percentages are 0-100. Unspecified LEDs / fields keep their previous values; the whole-strip `color` and `pixels` cannot be sent at the same time.

Other examples:

```json
{"op":"set","state":{"color":"#FFAA46","brightness":45,"on":true,"effect":{"type":"static"},"save":"now"}}
```

```json
{"op":"set","state":{"pixels":[{"index":3,"color":"#55AAFF"}],"save":"none"}}
```

```json
{"op":"set","state":{"effect":{"type":"static"},"save":"now"}}
```

```json
{"op":"set","state":{"on":false,"save":"now"}}
```

Changing only the color does not stop breathing; `static` stops breathing but keeps the color scheme; turning the light off keeps the effect. Off→on or a change in effect parameters restarts from the darkest end, and identical settings do not restart.

## Response and saving

After reassembly the response is `{"status":200,"body":{...}}`. The body uses the same format as the HTTP info/state and includes revision, saved, storageOk, and savePolicy. status is an application status code, not a GATT status.

| status | body | Meaning |
|---|---|---|
| 200 | info or complete state | Success |
| 400 | error.code is invalid_json / invalid_argument, applied=false | Configuration unchanged |
| 503 | complete state + error.code=storage_failed, applied=true | Applied, but the immediate save failed |

`save=auto` (the default when omitted) saves after about 1 second without changes; `now` saves before responding; `none` is a RAM preview and disables the current global auto-save until a subsequent auto / now / save command enables it. The save policy is shared state, and a Wi-Fi controller can also change or save it. get does not enable auto-save; determine save success from saved=true, not from ATT write success alone.

NVS is still state_v2 and is compatible with 2.0.0 (v2 / v3 / v4 from the 8-LED build and v5 from the 30-LED build are readable; new writes are 237-byte v6, and migration fills LEDs 8-71 for v2-v4 and LEDs 30-71 for v5 with warm yellow `#FFAA46`); both transports save the same set of settings, and `effect.gamma` also goes through the same validation and fill-in path. Power cycling restores the color scheme and effect; the breathing phase is not saved.

## GATT frame v1

Command and Response use the same framing: 6-byte header + non-empty payload.

| Offset | Size | Content |
|---|---|---|
| 0 | 1 | Version, fixed 01 |
| 1 | 1 | flags: bit0=START, bit1=END, the rest 0 |
| 2 | 2 | requestId, little endian, 1-65535; the response reuses it |
| 4 | 2 | sequence, little endian, incrementing continuously from 0 for each message |
| 6 | variable | JSON UTF-8 bytes, decoded only after reassembly |

The frame limit is `min(actual MTU - 3, kMaxFrame=512)`; the payload limit subtracts 6 more. MTU 23 → payload 14; MTU 247 → payload 238; MTU 517 → payload 506 (512 - 6). Old MTU-247 clients still work. The reassembled JSON is capped at `kMaxMessage=4096` in both directions; a 4096-byte message is 9 frames at MTU 517 (8×506 + 48). A single frame has START+END at the same time, flags=03. A split may fall in the middle of a UTF-8 character, but each fragment must not be decoded on its own.

`{"op":"get"}` with requestId=1:

```text
01 03 01 00 00 00 7B 22 6F 70 22 3A 22 67 65 74 22 7D
```

requestId is only for correlation; there is no deduplication cache and it is not a global idempotency key. The app increments it for each new request and may start again from 1 after reconnecting; the example reconnects before 65535 is used up.

The firmware sends only one indication at a time and waits for the BLE acknowledgment before sending the next. Android acknowledges automatically, but the app must still reassemble by ID / sequence and wait for END. The limit for acknowledging a single indication is 10 seconds; the limit for the interval between fragments of an unfinished request is 10 seconds; a recommended timeout for a complete request is 30 seconds.

Wrong framing, oversized data, out-of-order data, not subscribed, queue full, receive timeout, or indication failure disconnect the link without returning a JSON error. An unfinished request is not applied; if the link drops after a complete request has been received, it may already have been applied without the response having been received, so get first after reconnecting and do not automatically replay old operations. Cancelling the coroutine in the app likewise closes that session, avoiding leftover callbacks polluting later requests.

## Wi-Fi and BLE coexistence

Both transports share state and the validator, and all LED / Flash updates execute in the Arduino loop; BLE callbacks only check security and enqueue bounded packets. The last valid update actually applied takes effect; ordering is not based on the phone's time or requestId. Wi-Fi may modify state while BLE is in the middle of sending fragments; a BLE set applies its partial update against the state at the moment the complete request has been received. The response is a snapshot of that command's processing.

BLE does not turn off the AP; breathing does not wait for the app and does not write Flash frame by frame. Legacy web page operations still switch back to a solid whole-ring color, and their prompt is kept.

The ESP32-C3 shares the 2.4GHz radio and uses time-division coexistence; the fixed framework enables `CONFIG_ESP32_WIFI_SW_COEXIST_ENABLE`, and the build additionally checks this setting. Espressif lists the combination of SoftAP connecting / connected plus BLE as usable but with unstable performance, and it cannot be treated as two independent radios; latency, range, and simultaneous-connection stability need to be measured. See [ESP32-C3 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/coexist.html).

Build and host protocol tests have passed (including MTU-517 and frame boundaries); on-device 72-LED display, MTU 517 fragmentation (a 72-pixel set is 2,362 bytes in 5 frames), and v2-v5 NVS migration have all been validated on hardware, see [validation.md](validation.md).
