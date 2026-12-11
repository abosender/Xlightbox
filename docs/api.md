# Android／程式控制 API v1

韌體 **2.0.0 起**提供 JSON API，基底網址為 **`http://192.168.4.1`**。App 先連上有密碼的 `Xlightbox` Wi-Fi，直接呼叫 API，不需要透過 Captive Portal 登入。舊韌體只有 `/api/state`、`/api/light`，使用新版 API 前需重新燒錄。

機器可讀規格：[OpenAPI 3.0](openapi.yaml)。Android 整合：[完整 App、連線與權限](android.md)。

韌體 **2.1.0 起**同時提供 [BLE GATT API](ble-api.md)，共用本頁的 state／Update 欄位、驗證及 NVS 設定。HTTP 路徑保持相容；info 新增 transports、ble 能力資料。最後由裝置實際套用的有效更新生效，無論來自 Wi-Fi 或 BLE。

韌體 **2.2.0 起**的 `effect` 新增 `type:"flow"`（彗星流光）、`tail`（同時亮起的 LED 數，1～8）與 `curve`（`linear`／`easeIn`／`easeOut`／`easeInOut`／`cosine`）；`breathe` 也接受 `curve`。**2.2.1 起**尾巴以 gamma 1.8 從 head（1.0）均勻衰減到 0，`effect.gamma` 可設 0.5～3.0（預設 1.8，1.0 為線性），head 永遠最亮。**2.2.2 起**新增暫存 `type:"sound"`，讓 App 串流播放語音（TTS）用的亮度包絡；sound 永不寫入 NVS。舊 2.0／2.1 用戶端仍可只送 `static`／`breathe`，省略的新欄位會沿用目前值。

韌體 **2.3.0 起**新增常駐的聲音同步校正 `GET`／`POST /api/v1/calibration`：`dynamics`（0～100）與 `releaseMs`（10～200）是 App 產生 sound 包絡時必須套用的參數，設定成功會寫入 NVS 並標記 `calibrated=true`，重開機仍保留；`reset` 回到預設 18／50 並清除標記。App 只讀取並以唯讀方式顯示，不再自行提供輸入。

## 端點

| Method | 路徑 | 用途 |
|---|---|---|
| GET | `/api/v1/info` | 版本、裝置 ID、LED 數量、效果與限制 |
| GET | `/api/v1/state` | 完整配色、效果、亮度、開關、儲存狀態 |
| POST | `/api/v1/state` | 一次更新指定欄位，未指定者保持不變 |
| POST | `/api/v1/save` | 立即保存目前完整設定 |
| GET | `/api/v1/calibration` | 讀取聲音同步校正（Dynamics／Release） |
| POST | `/api/v1/calibration` | 設定或重設聲音同步校正並寫入 NVS |

POST 使用 `Content-Type: application/json` 與 `Content-Length`，最多 2048 bytes。不使用 query parameters 或 chunked body；完整 App 已設定固定長度傳輸。回應一律 JSON 並禁止快取。Wi-Fi 密碼是存取邊界，沒有額外 API token；最多 4 個 Wi-Fi 用戶端，最後被裝置接受的更新生效。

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
  "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100,"curve":"cosine"},
  "save":"now"
}
```

| 欄位 | 意義／限制 |
|---|---|
| `type` | `static`、`breathe`、`flow` 或 `sound`；有傳 effect 物件時必填（sound 另見下節） |
| `periodMs` | 完整「暗→亮→暗」週期，500～60000ms；初始 4000 |
| `minPercent` | 最暗時占總亮度的百分比，0～100；初始 10 |
| `maxPercent` | 最亮時占總亮度的百分比，0～100；初始 100，必須 ≥ minPercent |
| `curve` | `linear`／`easeIn`／`easeOut`／`easeInOut`／`cosine`；初始 `cosine` |

省略的參數保留先前值。8 顆使用相同的 `curve` 曲線（預設 cosine）與相位，各自保留顏色；這版不提供每顆獨立週期／相位。總亮度 60%、呼吸範圍 10～100% 時，等效總亮度在 6～60% 之間變化，最後再套用 `kMaxOutput=128` 的輸出上限。`minPercent=0` 會在週期底部熄滅；min=max 則固定倍率。

ESP32 自行計時，App 離線仍繼續。目標更新間隔 20ms（約 50fps），不逐幀寫入 Flash；同步 HTTP 伺服器的慢速／不完整請求仍可能延遲動畫，不宣稱硬即時。

開機、由關閉切為開啟，或改變 `effect.type`（static/breathe/flow/sound）時，由最暗端／0 重新開始；只改 `periodMs`／`minPercent`／`maxPercent`／`tail`／`curve`／`gamma` 會保留目前相位。相位不保存，重開機重新起算。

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
    {"index":2,"color":"#FFFF00"},{"index":3,"color":"#00FF00"},
    {"index":4,"color":"#00FFFF"},{"index":5,"color":"#0000FF"},
    {"index":6,"color":"#8000FF"},{"index":7,"color":"#FF0080"}
  ],
  "effect":{"type":"flow","periodMs":2000,"tail":3,"curve":"easeInOut"},
  "save":"now"
}
```

| 欄位 | 意義／限制 |
|---|---|
| `periodMs` | 頭部繞完一圈的時間，500～60000ms；初始 4000 |
| `tail` | 同時亮起的 LED 數（含頭部），1～8；初始 8 |
| `curve` | 頭部位置的曲線，選項同上；初始 `cosine` |
| `gamma` | 尾巴亮度 gamma，0.5～3.0；初始 1.8。1.0 為線性，數值越大尾巴越暗、越小越均勻 |

頭部最亮（固定 1.0），後方 `tail-1` 顆以 `factor = pow(1 - 距離/tail, gamma)` 漸暗，沒亮到的部分全暗；到結尾會繞回 index 0。`/api/v1/info` 的 `flow.gamma` 提供 `{min:0.5,max:3.0,default:1.8}`。顏色沿用目前 `pixels`，因此可先送配色再送 flow，或同一個請求一起送。韌體每 20ms 更新一次（約 50fps），不逐幀寫入 Flash，App 離線仍繼續。

## 聲音包絡（Sound，TTS 同步）

App 先在本地算好語音（TTS）的音量或亮度包絡，再一次把整段百分比串流給裝置，由板子在 `startDelayMs` 後按 `frameMs` 逐格播放，App 即可同時啟動 AudioTrack：

```json
{
  "on":true,
  "brightness":80,
  "color":"#FFFFFF",
  "effect":{"type":"sound","frameMs":40,"levels":[0,20,60,100,60,20,0],"minPercent":0,"maxPercent":100,"startDelayMs":200},
  "save":"none"
}
```

| 欄位 | 意義／限制 |
|---|---|
| `type` | 固定 `sound`；切到 sound 時 `levels` 必填 |
| `levels` | 每格亮度百分比陣列，1～500 個 0～100 整數；8 顆 LED 共用當下這一格 |
| `frameMs` | 每格持續時間，20～100ms；初始 40 |
| `minPercent`／`maxPercent` | 把 0～100 的 level 映射到 `min + (max-min)*level/100`；初始 0／100，映射後同樣套用總亮度與 `kMaxOutput` |
| `startDelayMs` | 送出後延後開始播放的毫秒數，0～2000；初始 0。延遲期間維持第一格 |

播放中亮度倍率為 `minPercent + (maxPercent-minPercent) * levels[min(elapsed/frameMs, count-1)] / 100`，其中 `elapsed` 自套用起算、已先扣掉 `startDelayMs`。超過最後一格後**維持最後一格**，直到下一次 state 請求；延遲期間維持第一格。切換到 sound 會從頭重播；切換到其他效果或關燈即停止並恢復原有相位行為。與其他效果一致，完全相同的 sound 設定（含 levels）不重播，需改變任一 level 或先切換到其他效果。

**sound 是暫存效果**：`save` 一律強制為 `none`（即使送 `auto`／`now` 也一樣），levels 不會寫入 NVS；此時 `saved` 回報 `false`。要保存的配色／亮度請另外送一般 state，NVS 會保留切到 sound 前的效果，重開機不會重播包絡。State 回應只摘要 `levelCount`，不回傳全部 levels：

```json
"effect":{"type":"sound","periodMs":4000,"minPercent":0,"maxPercent":100,"tail":8,"curve":"cosine","gamma":1.8,"frameMs":40,"startDelayMs":200,"levelCount":7}
```

單一請求仍受 2048 bytes 限制：500 格若每格 3 位數會接近上限，實務上常用 1～3 位數並控制長度。`/api/v1/info` 的 `sound` 提供 `{minFrameMs:20,maxFrameMs:100,defaultFrameMs:40,maxLevels:500,maxStartDelayMs:2000,persistent:false}`；2.3.0 起另含 `calibration`（見下節）。

## 聲音同步校正（Calibration，2.3.0）

校正值代表「App 算 sound 包絡時應採用的 Dynamics／Release」，由韌體保存、App 只讀取顯示。它與燈光配色／效果是兩份獨立設定：讀寫校正不會改變目前燈光，也不會寫入 `state_v2`。

`GET /api/v1/calibration`：

```json
{"apiVersion":1,"dynamics":18,"releaseMs":50,"calibrated":false}
```

從未設定或已重設時回預設 `dynamics=18`、`releaseMs=50`、`calibrated=false`。

`POST /api/v1/calibration` 可只帶其中一個欄位，未帶的沿用目前值：

```json
{"dynamics":24,"releaseMs":34}
```

成功後寫入 NVS，回應 200：

```json
{"apiVersion":1,"dynamics":24,"releaseMs":34,"calibrated":true}
```

重設回預設並清除校正標記：

```json
{"reset":true}
```

回應 `{"apiVersion":1,"dynamics":18,"releaseMs":50,"calibrated":false}`，同樣立即寫入 NVS。`reset` 必須是唯一欄位且值為 `true`。

| 欄位 | 意義／限制 |
|---|---|
| `dynamics` | 包絡對比：語音調 sigmoid 斜率 `k`，音樂調 gamma；整數 0～100，初始 18 |
| `releaseMs` | 包絡 release 時間，整數 10～200ms；初始 50 |
| `reset` | `true` 時回到預設且 `calibrated=false`，不可與其他欄位併用 |

未知欄位、錯誤型別、超出範圍、空 body `{}` 或非物件一律回 400 `invalid_argument` 且不改動任何值；NVS 寫入失敗回 503 `storage_failed`，此時 RAM 內校正值也維持原樣。校正值不隨長按 BOOT 恢復暖黃而重設，需明確送 `reset`。

```bash
curl -s http://192.168.4.1/api/v1/calibration
curl -s -X POST http://192.168.4.1/api/v1/calibration \
  -H 'Content-Type: application/json' -d '{"dynamics":24,"releaseMs":34}'
curl -s -X POST http://192.168.4.1/api/v1/calibration \
  -H 'Content-Type: application/json' -d '{"reset":true}'
```

`/api/v1/info` 的 `sound.calibration` 同步提供目前值，例如 `"calibration":{"dynamics":24,"releaseMs":34,"calibrated":true}`。完整量測與調參流程見 [聲音同步校正](sound-sync-calibration.md)；該文件與 `tools/sound_sync_calib.py` 由量測端維護。

## 保存與預覽

| `save` | 行為 |
|---|---|
| `auto`（預設） | 啟用自動保存，停止設定變更約 1 秒後寫入 NVS |
| `now` | 立即保存成功後才回應，之後維持自動保存 |
| `none` | 只套用 RAM，取消目前狀態的待處理自動保存 |

App 拖曳用 `none`，放開時送最後設定加 `now`。也可 `POST /api/v1/save`，body 為 `{}` 或空 body，保存當下**完整**狀態並恢復自動保存。

`sound` 是例外：無論 `save` 送什麼都強制 `none`，包絡與 levels 只留在 RAM。若在 sound 播放中呼叫 `/api/v1/save`，裝置會保存切換前的效果而非包絡（該次回應可能短暫顯示 `saved:true`，但重開機只會恢復切換前的效果）。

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
  "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100,"tail":8,"curve":"cosine","gamma":1.8},
  "saved":true,"storageOk":true,"savePolicy":"auto","maxOutput":128,"applied":true
}
```

回傳設定而非呼吸當下 PWM。`revision` 僅在配色／亮度／開關／效果參數改變時增加，開機歸零、32-bit 可回捲，不是跨重啟版本號或鎖。`savePolicy` 回傳 `auto` 或 `none`。App 每 1～2 秒讀取同步即可。sound 進行中 `saved` 通常為 `false`、`savePolicy` 為 `none`，`effect` 只帶 `frameMs`、`startDelayMs`、`levelCount`，不回傳整個 levels。

## 錯誤

| HTTP | error.code | 說明 |
|---|---|---|
| 400 | `invalid_json`／`invalid_argument` | 格式、型別、欄位或範圍錯誤；不修改設定 |
| 404 | `not_found` | 未知 `/api/v1/*` |
| 405 | `method_not_allowed` | Method 錯誤，Allow header 列出允許方法 |
| 413 | `payload_too_large` | JSON 超過 2048 bytes |
| 415 | `unsupported_media_type` | Content-Type 不是 application/json |
| 503 | `storage_failed` | state／save：已套用但立即保存失敗，回完整 state + error、applied=true；calibration：未寫入、值不變、applied=false |

一般錯誤：`{"error":{"code":"invalid_argument","message":"pixel index must be an integer in 0..7"},"applied":false}`。

503 時不可顯示「已儲存」；韌體會在自動保存模式重試。NVS 初始化失敗則需重啟／檢查分割區。2048-byte 限制在應用 handler 驗證，底層 WebServer 會先讀取請求，不是防止任意巨大請求耗盡記憶體的網路防護。此介面為本地 AP 控制用途。

## 舊網頁相容

`GET /api/state`、`POST /api/light` 保留原 form-urlencoded 介面。舊 GET 的 color 代表第 0 顆，新增 `advanced` 表示不同配色或呼吸。舊 POST 明確切回整圈同色恆亮，包括網頁的儲存、開關及亮度操作；網頁會顯示此提示，僅輪詢不會改動 App 效果。

舊 POST 必填 `color=#RRGGBB`、`brightness=0..100`、`on=0|1`；`save=1` 立即保存，`save=0` 或省略為自動保存。舊端點錯誤格式及錯誤 method 的 404 行為保持相容。

## NVS 與升級

namespace `xlightbox`／key `state_v2` 使用單一 45-byte blob 保存格式標記、8 顆 RGB、總亮度、開關、效果、`gammaQ`（gamma×50）與 CRC32，避免逐欄寫入形成混合設定。讀取檢查長度、格式、CRC 與範圍，無效資料回暖黃預設。

可讀 v2（42 bytes）、v3（44 bytes）與 v4（45 bytes）；v2／v3 載入 gamma 1.8，v4 讀取第 16 byte 的 `gammaQ`（25～150，對應 gamma 0.5～3.0）。舊 2.2.3 的 v4 記錄同長度同位移，其第 16 byte（舊 curveStrength，實板為 100）會解讀為 gamma 2.0；舊 Loop 曲線值 5 在五種曲線模型下視為損壞。保存一律寫成 v4，配色、tail、curve、gamma 均可保留。目前 API 不接受 `curveStrength`／`loop`；上述僅為舊 NVS 記錄的相容讀取行為。

僅在 `state_v2` 不存在時讀舊 `state` 64-bit 值，轉為 8 顆同色恆亮，自動保存後完成遷移。保留舊 key，但不再同步；降版會讀舊值而非新版最近配色，舊韌體不能顯示逐顆／呼吸。

聲音同步校正使用同一個 `xlightbox` namespace 的另一個 key `sound_cal`，內容是 11-byte blob：`XCL`、版本 1、`dynamics`、`releaseMs`、`calibrated`（0／1）與前 7 bytes 的 CRC32。它與 `state_v2` 完全分離：不存在或格式／CRC／範圍無效時回預設 18／50／`false`，不會讀取也不會遷移配色狀態；寫入校正同樣不影響 `state_v2`、目前燈光或舊 `state` key。長按 BOOT 的暖黃恢復只重設燈光，校正值保留到明確 POST `reset`。

保存後可恢復配色、模式與參數；未提交 RAM 預覽可能丟失。長按 BOOT 三秒恢復暖黃、40%、整圈同色恆亮並保存。暫存 `sound` 包絡不佔用 NVS：切到 sound 前的效果仍是最後保存值，重新開機不會重播。參考 [Espressif Preferences API](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html)。

## USB 診斷與網路

115200 baud 傳送 `?` 提供診斷 JSON，第 0 顆顏色為摘要。`apReady=true` 只表示初始化成功，不能證明手機收到訊號。第二行包含頻道、隱藏旗標、SSID 比對與 `txPowerQuarterDbm`；34 代表功率設定上限 8.5 dBm，並非射頻實測。2.1.0 新增第三行 firmwareVersion、bleReady、bleConnected、bleEncrypted；bleReady 表示初次廣播啟動成功，不代表手機已接收到。參考 [Espressif Wi-Fi API](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32c3/api-reference/network/esp_wifi.html)。

AP 無外網路由，HTTP 無 TLS。Android 應將請求綁定至裝置 Wi-Fi Network。原生 App 不需要 CORS；韌體不新增跨來源瀏覽器存取許可。新效果不改變既有 Captive Portal 路由。
