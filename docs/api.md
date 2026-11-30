# 韌體運作與 API

開機順序：初始化 GPIO4／燈環 → 讀取 NVS → 顯示燈光 → 啟動有密碼 SoftAP → DNS／HTTP。網路初始化失敗每 5 秒重試，燈光仍維持目前顏色。

頁面以單一在途 XHR 請求、80ms 合併快速操作、最新值佇列避免舊回應覆蓋新滑桿值；連線失敗保留最後操作並重試。閒置時約 1.8 秒讀回裝置狀態。所有 JS/CSS/HTML 放在韌體 Flash，不需要 CDN、LittleFS 或網際網路。

## GET /api/state

```json
{"color":"#FFAA46","brightness":40,"on":true,"saved":true,"storageOk":true,"maxOutput":128}
```

`brightness` 為 0–100。`maxOutput` 是 PWM 上限（0–255）；實際每色輸出約為 `RGB × brightness/100 × maxOutput/255`。`on=false` 輸出零，仍保留顏色及亮度。`saved` 代表目前 RAM 設定與成功保存的 NVS 值相同，`storageOk` 反映初始化／最近寫入結果。

## POST /api/light

Content-Type：`application/x-www-form-urlencoded`。必要欄位為 `color`、`brightness`、`on`，選填 `save`。

```text
color=%23FFAA46&brightness=40&on=1&save=1
```

`color` 僅接受 `#RRGGBB`，大小寫皆可；`brightness` 僅接受 0–100 的十進位整數；`on` 及 `save` 只接受字串 `0` 或 `1`。所有欄位驗證成功才一起套用。`save=0` 或省略時，停止變更約 1000ms 後保存；`save=1` 同步寫入後才回應。

成功回傳 200 與完整狀態。格式錯誤回傳 400 JSON 並保留原設定。立即保存失敗回傳 503 與狀態，燈光仍已套用，但 `saved=false`；網頁顯示保存錯誤。若 NVS 寫入暫時失敗，主迴圈每秒重試；若 NVS 初始化就失敗，需重新供電／檢查分割區，不會擅自清除 Flash。

不存在的 `/api/*` 或錯誤 method 回傳 404；其他未知路徑 302 到 `http://192.168.4.1/`。動態回應加 `Cache-Control: no-store`。此本地控制介面以 AP 密碼作為存取邊界，沒有個別使用者帳號。

## 設定保存

NVS namespace `xlightbox`、key `state`，使用 Preferences `putULong64` 保存單一值：

| bit | 內容 |
|---|---|
| 63–48 | 格式辨識 `0x5841`（含版本） |
| 47–33 | 保留為 0 |
| 32 | 開關 |
| 31–24 | 亮度百分比 |
| 23–16 | R |
| 15–8 | G |
| 7–0 | B |

讀取時驗證格式、保留位與亮度範圍；無資料或格式不符使用暖黃預設。單一 NVS 值避免 R/G/B/亮度各自寫入造成混合狀態。掉電時尚未提交的修改可能回到先前值；本設計沒有掉電偵測或備援電源。

DHCP 的預設 DNS 位址為 AP 自身，符合本韌體的萬用 DNS 配置，參考 [ESP-NETIF DNS 行為](https://docs.espressif.com/projects/esp-idf/en/v4.4.7/esp32c3/api-reference/network/esp_netif.html#_CPPv422esp_netif_set_dns_infoP11esp_netif_t20esp_netif_dns_type_tP20esp_netif_dns_info_t)。

參考：[Espressif Wi-Fi API](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/wifi.html)、[Preferences API](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html)、[DNSServer 實作](https://github.com/espressif/arduino-esp32/blob/2.0.17/libraries/DNSServer/src/DNSServer.cpp)。
