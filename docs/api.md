# Android／程式控制 API v1

韌體 **2.0.0 起**提供 JSON API，基底網址為 **`http://192.168.4.1`**。App 先連上有密碼的 `Xlightbox` Wi-Fi，直接呼叫 API，不需要透過 Captive Portal 登入。舊韌體只有 `/api/state`、`/api/light`，使用新版 API 前需重新燒錄。

機器可讀規格：[OpenAPI 3.0](openapi.yaml)。Android 整合：[連線、權限與 Kotlin 範例](android.md)。

韌體 **2.1.0 起**同時提供 [BLE GATT API](ble-api.md)，共用本頁的 state／Update 欄位、驗證及 NVS 設定。HTTP 路徑保持相容；info 新增 transports、ble 能力資料。最後由裝置實際套用的有效更新生效，無論來自 Wi-Fi 或 BLE。

韌體 **2.2.0 起**的 `effect` 新增 `type:"flow"`（彗星流光）、`tail`（同時亮起的 LED 數，1～72）與 `curve`（`linear`／`easeIn`／`easeOut`／`easeInOut`／`cosine`）；`breathe` 也接受 `curve`。**2.2.1 起**尾巴以 gamma 1.8 從 head（1.0）均勻衰減到 0，`effect.gamma` 可設 0.5～3.0（預設 1.8，1.0 為線性），head 永遠最亮。**2.2.2 起**客戶版改由編譯期數量決定 LED 數，不再固定 8（該版為 30 顆）。**2.2.3 起**為客戶 72 顆版本：`config::kLedCount=72`、`light::kCount=72`，`ledCount` 與驗證範圍同樣由編譯期數量決定；驗證訊息為 `pixels must contain 1..72 entries`、`pixel index must be an integer in 0..71`、`tail must be an integer in 1..72`。舊 2.0／2.1 用戶端仍可只送 `static`／`breathe`，省略的新欄位會沿用目前值。

## 端點

| Method | 路徑 | 用途 |
|---|---|---|
| GET | `/api/v1/info` | 版本、裝置 ID、LED 數量、效果與限制 |
| GET | `/api/v1/state` | 完整配色、效果、亮度、開關、儲存狀態 |
| POST | `/api/v1/state` | 一次更新指定欄位，未指定者保持不變 |
| POST | `/api/v1/save` | 立即保存目前完整設定 |

POST 使用 `Content-Type: application/json` 與 `Content-Length`，最多 4096 bytes（`info.maxRequestBytes=4096`）；超過時回 413 `payload_too_large`，訊息為 `JSON body exceeds 4096 bytes`。不使用 query parameters 或 chunked body；Kotlin 範例已設定固定長度傳輸。回應一律 JSON 並禁止快取。Wi-Fi 密碼是存取邊界，沒有額外 API token；最多 4 個 Wi-Fi 用戶端，最後被裝置接受的更新生效。

## 整圈同色、恆亮

`POST /api/v1/state`：

```json
{"color":"#FFAA46","brightness":45,"on":true,"effect":{"type":"static"},"save":"now"}
```

`color` 設定全部 72 顆。`brightness` 為 0～100 整數，`on` 為 JSON boolean。只改 `color` 不會停止原本的呼吸，切換恆亮須傳 `effect.type=static`。

## 每顆不同顏色

LED 編號 `0～71`，由燈條 DIN 接收資料的第一顆開始，順序依實際佈線；不保證順時針或頂端是第 0 顆。可先整條設黑，再單獨點亮 index 0 確認位置。

```json
{
  "pixels": [
    {"index":0,"color":"#FF0000"},
    {"index":1,"color":"#FF8000"},
    {"index":24,"color":"#FFFF00"},
    {"index":35,"color":"#00FF00"},
    {"index":47,"color":"#00FFFF"},
    {"index":71,"color":"#FF00FF"}
  ],
  "brightness":50,
  "on":true,
  "effect":{"type":"static"},
  "save":"now"
}
```

只改第 3 顆可送 `{"pixels":[{"index":3,"color":"#FFFFFF"}],"save":"auto"}`。一次可傳 1～72 筆，其他顆保留；`color` 與 `pixels` 不能同時出現。重複 index、超出範圍、未知欄位、錯誤型別或色碼均拒絕，整份驗證通過才一起套用。每顆可用 RGB 數值調整相對亮度，`brightness` 仍是整條總亮度。

## 呼吸燈

讓目前配色同步呼吸：

```json
{
  "on":true,
  "brightness":60,
  "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100,"curve":"cosine"},
  "save":"now"
}
```

| 欄位 | 意義／限制 |
|---|---|
| `type` | `static`、`breathe` 或 `flow`；有傳 effect 物件時必填 |
| `periodMs` | 完整「暗→亮→暗」週期，500～60000ms；初始 4000 |
| `minPercent` | 最暗時占總亮度的百分比，0～100；初始 10 |
| `maxPercent` | 最亮時占總亮度的百分比，0～100；初始 100，必須 ≥ minPercent |
| `curve` | `linear`／`easeIn`／`easeOut`／`easeInOut`／`cosine`；初始 `cosine` |

省略的參數保留先前值。72 顆使用相同的 `curve` 曲線（預設 cosine）與相位，各自保留顏色；這版不提供每顆獨立週期／相位。總亮度 60%、呼吸範圍 10～100% 時，等效總亮度在 6～60% 之間變化，最後再套用 `kMaxOutput=128` 的輸出上限。`minPercent=0` 會在週期底部熄滅；min=max 則固定倍率。

ESP32 自行計時，App 離線仍繼續。目標更新間隔 20ms（約 50fps），不逐幀寫入 Flash；同步 HTTP 伺服器的慢速／不完整請求仍可能延遲動畫，不宣稱硬即時。

開機、由關閉切為開啟，或改變 `effect.type`（static/breathe/flow）時，由最暗端／0 重新開始；只改 `periodMs`／`minPercent`／`maxPercent`／`tail`／`curve`／`gamma` 會保留目前相位。相位不保存，重開機重新起算。

- 停止呼吸並保留配色、以總亮度恆亮：`{"effect":{"type":"static"},"save":"now"}`。
- 關燈但保留配色與效果：`{"on":false,"save":"now"}`。
- 重新開燈：`{"on":true,"save":"now"}`。

## 流光（Flow）

彗星般的流光由韌體自行計算，App 只要送一次設定：

```json
{
  "on":true,
  "brightness":60,
  "pixels":[
    {"index":0,"color":"#FF0000"},{"index":1,"color":"#FF8000"},
    {"index":2,"color":"#FFFF00"},{"index":3,"color":"#00FF00"}
  ],
  "effect":{"type":"flow","periodMs":2000,"tail":3,"curve":"easeInOut"},
  "save":"now"
}
```

| 欄位 | 意義／限制 |
|---|---|
| `periodMs` | 頭部繞完一圈的時間，500～60000ms；初始 4000 |
| `tail` | 同時亮起的 LED 數（含頭部），1～72；初始 8 |
| `curve` | 頭部位置的曲線，選項同上；初始 `cosine` |
| `gamma` | 尾巴亮度 gamma，0.5～3.0；初始 1.8。1.0 為線性，數值越大尾巴越暗、越小越均勻 |

頭部最亮（固定 1.0），後方 `tail-1` 顆以 `factor = pow(1 - 距離/tail, gamma)` 漸暗，沒亮到的部分全暗；到結尾會繞回 index 0。`/api/v1/info` 的 `flow.gamma` 提供 `{min:0.5,max:3.0,default:1.8}`。顏色沿用目前 `pixels`，因此可先送配色再送 flow，或同一個請求一起送。韌體每 20ms 更新一次（約 50fps），不逐幀寫入 Flash，App 離線仍繼續。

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
  "apiVersion":1,"revision":2,"on":true,"brightness":60,"ledCount":72,
  "pixels":[
    {"index":0,"color":"#FF0000"},{"index":1,"color":"#FF4000"},
    {"index":2,"color":"#FF8000"},{"index":3,"color":"#FFBF00"},
    {"index":4,"color":"#FFFF00"},{"index":5,"color":"#BFFF00"},
    {"index":6,"color":"#80FF00"},{"index":7,"color":"#40FF00"},
    {"index":8,"color":"#00FF00"},{"index":9,"color":"#00FF40"},
    {"index":10,"color":"#00FF80"},{"index":11,"color":"#00FFBF"},
    {"index":12,"color":"#00FFFF"},{"index":13,"color":"#00BFFF"},
    {"index":14,"color":"#0080FF"},{"index":15,"color":"#0040FF"},
    {"index":16,"color":"#0000FF"},{"index":17,"color":"#4000FF"},
    {"index":18,"color":"#8000FF"},{"index":19,"color":"#BF00FF"},
    {"index":20,"color":"#FF00FF"},{"index":21,"color":"#FF00BF"},
    {"index":22,"color":"#FF0080"},{"index":23,"color":"#FF0040"},
    {"index":24,"color":"#FF0000"},{"index":25,"color":"#FF4000"},
    {"index":26,"color":"#FF8000"},{"index":27,"color":"#FFBF00"},
    {"index":28,"color":"#FFFF00"},{"index":29,"color":"#BFFF00"},
    {"index":30,"color":"#80FF00"},{"index":31,"color":"#40FF00"},
    {"index":32,"color":"#00FF00"},{"index":33,"color":"#00FF40"},
    {"index":34,"color":"#00FF80"},{"index":35,"color":"#00FFBF"},
    {"index":36,"color":"#00FFFF"},{"index":37,"color":"#00BFFF"},
    {"index":38,"color":"#0080FF"},{"index":39,"color":"#0040FF"},
    {"index":40,"color":"#0000FF"},{"index":41,"color":"#4000FF"},
    {"index":42,"color":"#8000FF"},{"index":43,"color":"#BF00FF"},
    {"index":44,"color":"#FF00FF"},{"index":45,"color":"#FF00BF"},
    {"index":46,"color":"#FF0080"},{"index":47,"color":"#FF0040"},
    {"index":48,"color":"#FF0000"},{"index":49,"color":"#FF4000"},
    {"index":50,"color":"#FF8000"},{"index":51,"color":"#FFBF00"},
    {"index":52,"color":"#FFFF00"},{"index":53,"color":"#BFFF00"},
    {"index":54,"color":"#80FF00"},{"index":55,"color":"#40FF00"},
    {"index":56,"color":"#00FF00"},{"index":57,"color":"#00FF40"},
    {"index":58,"color":"#00FF80"},{"index":59,"color":"#00FFBF"},
    {"index":60,"color":"#00FFFF"},{"index":61,"color":"#00BFFF"},
    {"index":62,"color":"#0080FF"},{"index":63,"color":"#0040FF"},
    {"index":64,"color":"#0000FF"},{"index":65,"color":"#4000FF"},
    {"index":66,"color":"#8000FF"},{"index":67,"color":"#BF00FF"},
    {"index":68,"color":"#FF00FF"},{"index":69,"color":"#FF00BF"},
    {"index":70,"color":"#FF0080"},{"index":71,"color":"#FF0040"}
  ],
  "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100,"tail":8,"curve":"cosine","gamma":1.8},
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
| 413 | `payload_too_large` | JSON 超過 4096 bytes |
| 415 | `unsupported_media_type` | Content-Type 不是 application/json |
| 503 | `storage_failed` | 已套用但立即保存失敗；回完整 state + error，applied=true |

一般錯誤：`{"error":{"code":"invalid_argument","message":"pixel index must be an integer in 0..71"},"applied":false}`。

503 時不可顯示「已儲存」；韌體會在自動保存模式重試。NVS 初始化失敗則需重啟／檢查分割區。4096-byte 限制在應用 handler 驗證，底層 WebServer 會先讀取請求，不是防止任意巨大請求耗盡記憶體的網路防護。此介面為本地 AP 控制用途。

## 舊網頁相容

`GET /api/state`、`POST /api/light` 保留原 form-urlencoded 介面。舊 GET 的 color 代表第 0 顆，新增 `advanced` 表示不同配色或呼吸。舊 POST 明確切回整圈同色恆亮，包括網頁的儲存、開關及亮度操作；網頁會顯示此提示，僅輪詢不會改動 App 效果。

舊 POST 必填 `color=#RRGGBB`、`brightness=0..100`、`on=0|1`；`save=1` 立即保存，`save=0` 或省略為自動保存。舊端點錯誤格式及錯誤 method 的 404 行為保持相容。

## NVS 與升級

namespace `xlightbox`／key `state_v2` 使用單一 237-byte blob（v6）保存格式標記、72 顆 RGB、總亮度、開關、效果、`gammaQ`（gamma×50）與 CRC32，避免逐欄寫入形成混合設定。版本 byte 為 6（第 4 byte 同時記錄 LED 數 72），`gammaQ` 在第 16 byte，顏色從第 17 byte 起（21 + 72×3）。讀取檢查長度、格式、CRC 與範圍，無效資料回暖黃預設。

可讀舊格式：8 顆的 v2（42 bytes = 18 + 8×3）、v3（44 bytes）、v4（45 bytes），以及 30 顆的 v5（111 bytes = 21 + 30×3）；v2／v3 載入 gamma 1.8，v4／v5 讀取第 16 byte 的 `gammaQ`（25～150，對應 gamma 0.5～3.0）。遷移時保留已存顏色（v2～v4 為 LED 0～7、v5 為 LED 0～29），其餘 LED（v2～v4 為 8～71、v5 為 30～71）填入預設暖黃 `#FFAA46`，gamma／tail／curve 沿用，下一次保存寫成 v6。早期 curve-strength 版本的 v4 記錄同長度同位移，其第 16 byte（舊 curveStrength，實板為 100）會解讀為 gamma 2.0；舊 Loop 曲線值 5 在五種曲線模型下視為損壞。目前 API 不接受 `curveStrength`／`loop`；上述僅為舊 NVS 記錄的相容讀取行為。

僅在 `state_v2` 不存在時讀舊 `state` 64-bit 值，轉為整條同色恆亮，自動保存後完成遷移。保留舊 key，但不再同步；降版會讀舊值而非新版最近配色，舊韌體不能顯示逐顆／呼吸。

保存後可恢復配色、模式與參數；未提交 RAM 預覽可能丟失。長按 BOOT 三秒恢復暖黃、45%、整圈同色恆亮並保存。參考 [Espressif Preferences API](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html)。

## USB 診斷與網路

115200 baud 傳送 `?` 提供診斷 JSON，第 0 顆顏色為摘要。`apReady=true` 只表示初始化成功，不能證明手機收到訊號。第二行包含頻道、隱藏旗標、SSID 比對與 `txPowerQuarterDbm`；34 代表功率設定上限 8.5 dBm，並非射頻實測。2.1.0 新增第三行 firmwareVersion、bleReady、bleConnected、bleEncrypted；bleReady 表示初次廣播啟動成功，不代表手機已接收到。參考 [Espressif Wi-Fi API](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32c3/api-reference/network/esp_wifi.html)。

AP 無外網路由，HTTP 無 TLS。Android 應將請求綁定至裝置 Wi-Fi Network。原生 App 不需要 CORS；韌體不新增跨來源瀏覽器存取許可。新效果不改變既有 Captive Portal 路由。
