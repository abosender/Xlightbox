# BLE API v1（韌體 2.1.0 起）

ESP32-C3 同時啟動 `Xlightbox` Wi-Fi AP 與 BLE Peripheral。硬體接線不變，不需額外藍牙模組。BLE 可在手機未連裝置 Wi-Fi 時單獨控制，也可與 Wi-Fi 控制者同時使用。

## 服務與安全

| 項目 | 值 |
|---|---|
| 廣播名稱 | `Xlightbox`，完整名稱可能在 scan response |
| Service UUID | `67d4c100-8c7a-4b75-9f55-23d61482a001` |
| Command characteristic | `67d4c101-8c7a-4b75-9f55-23d61482a001`，Write with response，要求加密 |
| Response characteristic | `67d4c102-8c7a-4b75-9f55-23d61482a001`，Indicate，僅向已加密連線傳送 |
| Response CCCD | `00002902-0000-1000-8000-00805f9b34fb`，寫入 `02 00` |
| 連線數 | 最多 1 台 BLE central；Wi-Fi 仍最多 4 台 |

App 以 service UUID 掃描，不能只依名稱判斷。多台裝置用 `info.deviceId`（Wi-Fi AP MAC）區分；BLE address 不一定等於此 ID。

依本次確認，採系統配對、bonding、Just Works 加密；BLE 不輸入 Wi-Fi 密碼。首次連線接受系統配對提示，之後使用保存的金鑰。沒有螢幕／配對碼核對，因此沒有 MITM 身分核對，也沒有新手機白名單或實體按鍵限制；附近裝置可以嘗試配對。拒絕配對、加密失敗就不能控制。BOOT 三秒仍僅重設燈光，不刪除 bond。

實作採固定 [NimBLE-Arduino 2.3.6](https://github.com/h2zero/NimBLE-Arduino/tree/2.3.6)，其 [server 範例](https://github.com/h2zero/NimBLE-Arduino/blob/2.3.6/examples/NimBLE_Server/NimBLE_Server.ino)說明加密屬性與回呼。韌體另檢查加密狀態及 indication 訂閱才接受指令。

## 呼叫流程

1. 取得 Android 藍牙權限、啟用藍牙，以 UUID 掃描並選擇裝置。
2. GATT connect → 等待系統配對／bond → discover services。
3. 可要求 MTU 247；使用 callback 回報的實際值。未協商則按 MTU 23。
4. 呼叫 `setCharacteristicNotification(response, true)`，再將 CCCD 寫成 `02 00`，等待 descriptor write 成功。
5. 送 `info`、`get`，之後送 `set` 或 `save`。每個 fragment 用 Write with response 並等待 callback，完整 response 收完才能開始下一個請求。
6. 閒置時每 1～2 秒 `get` 同步 Wi-Fi 更新；沒有主動狀態推播，呼吸不逐幀傳輸。

完整 Android App（HTTP）在 [`examples/android/`](../examples/android/README.md)；BLE 協定與整合方式見本頁與 [android-ble.md](android-ble.md)。舊 Kotlin BLE client 範例已由完整 App 取代、移除。

## JSON API

先將 UTF-8 JSON 編成下節的 GATT frames，不能直接寫裸 JSON。完整 JSON（含 envelope）最多 2048 bytes。

| BLE request | 對應 Wi-Fi API | 回應 body |
|---|---|---|
| `{"op":"info"}` | `GET /api/v1/info` | 版本、deviceId、能力、transports、BLE 規格 |
| `{"op":"get"}` | `GET /api/v1/state` | 完整燈光及保存狀態 |
| `{"op":"set","state":{...}}` | `POST /api/v1/state` | 套用後的完整 state |
| `{"op":"save"}` | `POST /api/v1/save` | 立即保存後的完整 state |

`state` 沿用 [HTTP API](api.md) 的 Update schema。`op` 大小寫敏感；未知欄位拒絕。`info/get/save` 不接受額外 state。完整 set 驗證成功才套用，不會只改前幾顆。

**8 顆各自不同色、4 秒同步呼吸並保存：**

```json
{
  "op": "set",
  "state": {
    "on": true,
    "brightness": 60,
    "pixels": [
      {"index":0,"color":"#FF0000"},
      {"index":1,"color":"#FF8000"},
      {"index":2,"color":"#FFFF00"},
      {"index":3,"color":"#00FF00"},
      {"index":4,"color":"#00FFFF"},
      {"index":5,"color":"#0000FF"},
      {"index":6,"color":"#8000FF"},
      {"index":7,"color":"#FF00FF"}
    ],
    "effect": {"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100},
    "save": "now"
  }
}
```

每顆 RGB 獨立，呼吸週期／明暗範圍共用；未支援每顆不同頻率或相位。週期 500～60000ms，亮度及明暗百分比 0～100。未指定的 LED／欄位保留原值；整圈 `color` 與 `pixels` 不能同時傳送。

其他範例：

```json
{"op":"set","state":{"color":"#FFAA46","brightness":40,"on":true,"effect":{"type":"static"},"save":"now"}}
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

**TTS 亮度包絡（暫存 sound）：**

```json
{"op":"set","state":{"color":"#FFFFFF","brightness":80,"effect":{"type":"sound","frameMs":40,"levels":[0,20,60,100,60,20,0],"minPercent":0,"maxPercent":100,"startDelayMs":200},"save":"none"}}
```

`sound` 與 HTTP 走同一驗證路徑：`levels` 1～500 個 0～100、`frameMs` 20～100（初始 40）、`startDelayMs` 0～2000（初始 0）；8 顆 LED 共用當下 level，播放完維持最後一格。切到 sound 時 `save` 一律強制 `none`，levels 不寫 NVS，`saved` 回報 `false`；state 回應只帶 `frameMs`／`startDelayMs`／`levelCount`。細節見 [HTTP API](api.md)。

只改顏色不停止呼吸；`static` 停止呼吸但保留配色；關燈保留效果。關→開或效果參數改變會從最暗端重啟，相同設定不重啟。

## 回應與保存

重組後回應為 `{"status":200,"body":{...}}`。body 使用 HTTP info/state 相同格式，包含 revision、saved、storageOk、savePolicy。status 是應用狀態碼，不是 GATT status。

| status | body | 意義 |
|---|---|---|
| 200 | info 或完整 state | 成功 |
| 400 | error.code 為 invalid_json／invalid_argument，applied=false | 未改動設定 |
| 503 | 完整 state + error.code=storage_failed，applied=true | 已套用，但立即保存失敗 |

`save=auto`（省略時預設）約 1 秒不再變動後保存；`now` 回應前保存；`none` 是 RAM 預覽並停用目前全域自動保存，直到後續 auto／now／save 指令啟用。保存策略為共用狀態，Wi-Fi 控制者也可修改或保存它。get 不啟用自動保存；以 saved=true 判斷保存成功，不能只看 ATT write 成功。

NVS 仍為 state_v2，與 2.0.0 相容（v2／v3／v4 可讀，新寫入為 45-byte v4）；兩種傳輸保存同一組設定，`effect.gamma` 也走同一驗證與補值路徑。重新供電恢復配色與效果，呼吸相位不保存。暫存 `sound` 包絡不寫 NVS：播放中呼叫 `save` 會保存切換前的效果，重開機不重播。

## GATT frame v1

Command 與 Response 使用相同 framing：6-byte header + 非空 payload。

| Offset | 大小 | 內容 |
|---|---|---|
| 0 | 1 | 版本，固定 01 |
| 1 | 1 | flags：bit0=START、bit1=END，其餘 0 |
| 2 | 2 | requestId，little endian，1～65535；回應沿用 |
| 4 | 2 | sequence，little endian，每個訊息從 0 連續遞增 |
| 6 | 可變 | JSON UTF-8 bytes，重組後才解碼 |

frame 上限 `min(實際 MTU - 3, 244)`；payload 上限再扣 6。MTU 23 → payload 14；MTU 247 → payload 238。即使 MTU 517 仍限制 frame ≤244。單一 frame 同時 START+END，flags=03。可在 UTF-8 字元中間分段，不可將每段各自解碼。

requestId=1 的 `{"op":"get"}`：

```text
01 03 01 00 00 00 7B 22 6F 70 22 3A 22 67 65 74 22 7D
```

requestId 只作關聯，沒有去重快取，不是全域冪等鍵。App 每次新請求遞增，重新連線可從 1 開始；範例在用完 65535 前重連。

韌體每次只送一個 indication，等 BLE acknowledgment 後才送下一個。Android 自動確認，但 App 仍須依 ID／sequence 重組並等待 END。單次 indication 確認上限 10 秒；未完成 request 的 fragment 間隔上限 10 秒；完整請求建議逾時 30 秒。

錯誤 framing、超長、亂序、未訂閱、佇列滿、接收逾時或 indication 失敗會斷線，不回 JSON error。未完成 request 不套用；完整 request 收到後若斷線，可能已套用但未收到回應，重連後先 get，不自動重播舊操作。App 取消 coroutine 同樣關閉該 session，避免殘留 callback 污染後續請求。

## Wi-Fi 與 BLE 共存

兩種傳輸共用狀態與驗證器，所有 LED／Flash 更新在 Arduino loop 執行；BLE callback 只檢查安全及做有界封包入列。最後實際套用的有效更新生效，不依手機時間或 requestId 排序。Wi-Fi 可在 BLE 傳送分段期間修改狀態；BLE set 以完整收到後的當下狀態套用部分更新。回應是該次指令處理時的快照。

BLE 不關閉 AP；呼吸不等待 App、不逐幀寫 Flash。舊網頁操作仍會切回整圈同色恆亮，其提示保留。

ESP32-C3 共用 2.4GHz 射頻，採時分共存；固定框架啟用 `CONFIG_ESP32_WIFI_SW_COEXIST_ENABLE`，編譯時另檢查此設定。Espressif 將 SoftAP 連線中／已連線加 BLE 的組合列為可用但效能不穩定，不能視為兩個獨立無線電；需實測延遲、距離及同時連線穩定性。參考 [ESP32-C3 RF coexistence](https://docs.espressif.com/projects/esp-idf/en/stable/esp32c3/api-guides/coexist.html)。

已通過編譯與主機協定測試，尚未新版 BLE 燒錄、Android 真機配對及雙無線壓力驗收，見 [validation.md](validation.md)。
