# Android／程式控制 API v1

韌體 **2.0.0 起**提供 JSON API，基底網址為 **`http://192.168.4.1`**。App 先連上有密碼的 `Xlightbox` Wi-Fi，直接呼叫 API，不需要透過 Captive Portal 登入。舊韌體只有 `/api/state`、`/api/light`，使用新版 API 前需重新燒錄。

機器可讀規格：[OpenAPI 3.0](openapi.yaml)。Android 整合：[連線、權限與 Kotlin 範例](android.md)。

韌體 **2.1.0 起**同時提供 [BLE GATT API](ble-api.md)，共用本頁的 state／Update 欄位、驗證及 NVS 設定。HTTP 路徑保持相容；info 新增 transports、ble 能力資料。最後由裝置實際套用的有效更新生效，無論來自 Wi-Fi 或 BLE。

## 端點

| Method | 路徑 | 用途 |
|---|---|---|
| GET | `/api/v1/info` | 版本、裝置 ID、LED 數量、效果與限制 |
| GET | `/api/v1/state` | 完整配色、效果、亮度、開關、儲存狀態 |
| POST | `/api/v1/state` | 一次更新指定欄位，未指定者保持不變 |
| POST | `/api/v1/save` | 立即保存目前完整設定 |

POST 使用 `Content-Type: application/json` 與 `Content-Length`，最多 2048 bytes。不使用 query parameters 或 chunked body；Kotlin 範例已設定固定長度傳輸。回應一律 JSON 並禁止快取。Wi-Fi 密碼是存取邊界，沒有額外 API token；最多 4 個 Wi-Fi 用戶端，最後被裝置接受的更新生效。

## 整圈同色、恆亮

`POST /api/v1/state`：

```json
{"color":"#FFAA46","brightness":40,"on":true,"effect":{"type":"static"},"save":"now"}
```

`color` 設定全部 8 顆。`brightness` 為 0～100 整數，`on` 為 JSON boolean。只改 `color` 不會停止原本的呼吸，切換恆亮須傳 `effect.type=static`。

## 每顆不同顏色

LED 編號 `0～7`，由燈環 DIN 接收資料的第一顆開始，順序依實際佈線；不保證順時針或頂端是第 0 顆。可先整圈設黑，再單獨點亮 index 0 確認位置。

```json
{
  "pixels": [
    {"index":0,"color":"#FF0000"},
    {"index":1,"color":"#FF8000"},
    {"index":2,"color":"#FFFF00"},
    {"index":3,"color":"#00FF00"},
    {"index":4,"color":"#00FFFF"},
    {"index":5,"color":"#0000FF"},
    {"index":6,"color":"#8000FF"},
    {"index":7,"color":"#FF0080"}
  ],
  "brightness":50,
  "on":true,
  "effect":{"type":"static"},
  "save":"now"
}
```

只改第 3 顆可送 `{"pixels":[{"index":3,"color":"#FFFFFF"}],"save":"auto"}`。一次可傳 1～8 筆，其他顆保留；`color` 與 `pixels` 不能同時出現。重複 index、超出範圍、未知欄位、錯誤型別或色碼均拒絕，整份驗證通過才一起套用。每顆可用 RGB 數值調整相對亮度，`brightness` 仍是整圈總亮度。

## 呼吸燈

讓目前配色同步呼吸：

```json
{
  "on":true,
  "brightness":60,
  "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100},
  "save":"now"
}
```

| 欄位 | 意義／限制 |
|---|---|
| `type` | `static` 或 `breathe`；有傳 effect 物件時必填 |
| `periodMs` | 完整「暗→亮→暗」週期，500～60000ms；初始 4000 |
| `minPercent` | 最暗時占總亮度的百分比，0～100；初始 10 |
| `maxPercent` | 最亮時占總亮度的百分比，0～100；初始 100，必須 ≥ minPercent |

省略的參數保留先前值。8 顆使用相同的平滑 cosine 曲線與相位，各自保留顏色；這版不提供每顆獨立週期／相位。總亮度 60%、呼吸範圍 10～100% 時，等效總亮度在 6～60% 之間變化，最後再套用 `kMaxOutput=128` 的輸出上限。`minPercent=0` 會在週期底部熄滅；min=max 則固定倍率。

ESP32 自行計時，App 離線仍繼續。目標更新間隔 20ms（約 50fps），不逐幀寫入 Flash；同步 HTTP 伺服器的慢速／不完整請求仍可能延遲動畫，不宣稱硬即時。

開機、由關閉切為開啟，或改變效果參數時，由最暗端重新開始；單純改色／總亮度或重送完全相同設定不重啟相位。相位不保存，重開機重新起算。

- 停止呼吸並保留配色、以總亮度恆亮：`{"effect":{"type":"static"},"save":"now"}`。
- 關燈但保留配色與效果：`{"on":false,"save":"now"}`。
- 重新開燈：`{"on":true,"save":"now"}`。

## 保存與預覽

| `save` | 行為 |
|---|---|
| `auto`（預設） | 啟用自動保存，停止設定變更約 1 秒後寫入 NVS |
| `now` | 立即保存成功後才回應，之後維持自動保存 |
| `none` | 只套用 RAM，取消目前狀態的待處理自動保存 |

App 拖曳用 `none`，放開時送最後設定加 `now`。也可 `POST /api/v1/save`，body 為 `{}` 或空 body，保存當下**完整**狀態並恢復自動保存。

`none` 是整個裝置的政策，不是私人草稿；其他用戶端後續送 `auto`／`now` 或操作網頁，可能把當時完整狀態一起保存。多人使用時，請將要保存的完整配色／效果與 `save=now` 放在同一個 state 請求。

`saved=true` 表示目前設定與成功保存的內容相同。逾時不代表裝置未套用，請 GET 確認或重送相同設定；相同內容不增加 revision、不重複寫入、不重啟呼吸，保存政策仍照請求處理。

## 狀態回應

GET 或成功 POST state／save 回傳相同結構：

```json
{
  "apiVersion":1,"revision":2,"on":true,"brightness":60,"ledCount":8,
  "pixels":[
    {"index":0,"color":"#FF0000"},{"index":1,"color":"#FF8000"},
    {"index":2,"color":"#FFFF00"},{"index":3,"color":"#00FF00"},
    {"index":4,"color":"#00FFFF"},{"index":5,"color":"#0000FF"},
    {"index":6,"color":"#8000FF"},{"index":7,"color":"#FF0080"}
  ],
  "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100},
  "saved":true,"storageOk":true,"savePolicy":"auto","maxOutput":128,"applied":true
}
```

回傳設定而非呼吸當下 PWM。`revision` 僅在配色／亮度／開關／效果參數改變時增加，開機歸零、32-bit 可回捲，不是跨重啟版本號或鎖。`savePolicy` 回傳 `auto` 或 `none`。App 每 1～2 秒讀取同步即可。

## 錯誤

| HTTP | error.code | 說明 |
|---|---|---|
| 400 | `invalid_json`／`invalid_argument` | 格式、型別、欄位或範圍錯誤；不修改設定 |
| 404 | `not_found` | 未知 `/api/v1/*` |
| 405 | `method_not_allowed` | Method 錯誤，Allow header 列出允許方法 |
| 413 | `payload_too_large` | JSON 超過 2048 bytes |
| 415 | `unsupported_media_type` | Content-Type 不是 application/json |
| 503 | `storage_failed` | 已套用但立即保存失敗；回完整 state + error，applied=true |

一般錯誤：`{"error":{"code":"invalid_argument","message":"pixel index must be an integer in 0..7"},"applied":false}`。

503 時不可顯示「已儲存」；韌體會在自動保存模式重試。NVS 初始化失敗則需重啟／檢查分割區。2048-byte 限制在應用 handler 驗證，底層 WebServer 會先讀取請求，不是防止任意巨大請求耗盡記憶體的網路防護。此介面為本地 AP 控制用途。

## 舊網頁相容

`GET /api/state`、`POST /api/light` 保留原 form-urlencoded 介面。舊 GET 的 color 代表第 0 顆，新增 `advanced` 表示不同配色或呼吸。舊 POST 明確切回整圈同色恆亮，包括網頁的儲存、開關及亮度操作；網頁會顯示此提示，僅輪詢不會改動 App 效果。

舊 POST 必填 `color=#RRGGBB`、`brightness=0..100`、`on=0|1`；`save=1` 立即保存，`save=0` 或省略為自動保存。舊端點錯誤格式及錯誤 method 的 404 行為保持相容。

## NVS 與升級

namespace `xlightbox`／key `state_v2` 使用單一 42-byte blob 保存格式標記、8 顆 RGB、總亮度、開關、效果與 CRC32，避免逐欄寫入形成混合設定。讀取檢查長度、格式、CRC 與範圍，無效資料回暖黃預設。

僅在 `state_v2` 不存在時讀舊 `state` 64-bit 值，轉為 8 顆同色恆亮，自動保存後完成遷移。保留舊 key，但不再同步；降版會讀舊值而非新版最近配色，舊韌體不能顯示逐顆／呼吸。

保存後可恢復配色、模式與參數；未提交 RAM 預覽可能丟失。長按 BOOT 三秒恢復暖黃、40%、整圈同色恆亮並保存。參考 [Espressif Preferences API](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html)。

## USB 診斷與網路

115200 baud 傳送 `?` 提供診斷 JSON，第 0 顆顏色為摘要。`apReady=true` 只表示初始化成功，不能證明手機收到訊號。第二行包含頻道、隱藏旗標、SSID 比對與 `txPowerQuarterDbm`；34 代表功率設定上限 8.5 dBm，並非射頻實測。2.1.0 新增第三行 firmwareVersion、bleReady、bleConnected、bleEncrypted；bleReady 表示初次廣播啟動成功，不代表手機已接收到。參考 [Espressif Wi-Fi API](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32c3/api-reference/network/esp_wifi.html)。

AP 無外網路由，HTTP 無 TLS。Android 應將請求綁定至裝置 Wi-Fi Network。原生 App 不需要 CORS；韌體不新增跨來源瀏覽器存取許可。新效果不改變既有 Captive Portal 路由。
