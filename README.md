# Xlightbox 迷你燈箱

ESP32-C3 SuperMini + 72 顆 WS2812 RGB 燈條（客戶版）。燈條由自己的 USB 5V 電源供電、與開發板共地，資料經 74AHCT125 位準轉換後送入 DIN，開發板只負責送資料。開機先恢復最後一次儲存的燈光，再建立 `Xlightbox` Wi-Fi AP 與 BLE 服務，讓手機透過 Captive Portal 或 Android App 設定。

## 已設定的功能

- 72 顆同色或各自不同色；首次開機暖黃 `#FFAA46`，亮度 45%。
- WPA2 密碼式 AP，SSID `Xlightbox`；公開範例密碼為 `12345678`，可用本機 `include/secrets.h` 設定自己的密碼。
- 固定入口 **http://192.168.4.1/**，萬用 DNS 與常見 Android／Apple／Windows HTTP 探測導向。
- 繁體中文手機頁面：選色、快捷色、亮度、開關、恢復暖黃、立即儲存，全程不依賴外網。
- 調整後約 1 秒自動寫入 NVS，單一版本化 blob（v6，237 bytes）保存 72 顆配色／亮度／開關／效果；相同值不重複寫入，舊 v2／v3／v4（8 顆）與 v5（30 顆）設定可自動遷移。
- JSON API 支援 Android／程式控制整圈、指定 LED、同步呼吸與彗星流光，以及暫存預覽／立即保存。呼吸與流光週期可設 0.5～60 秒，由裝置執行。
- 韌體 2.1.0 新增加密 BLE GATT，與 Wi-Fi 同時啟用並共用設定；1 台 BLE central，系統配對與 bonding。
- 韌體 2.2.0 新增 native `flow` 效果（`tail` 1～72 顆、`curve` 五種）與 breathe `curve`；2.2.1 起尾巴預設以 gamma 1.8 從 head（1.0）均勻衰減，`effect.gamma` 可在 0.5～3.0 間調整（1.0 為線性），head 永遠最亮。設定一次後由板子自行動畫，App 不需逐幀呼叫 API。
- 韌體 2.2.2 為客戶 30 顆版本；**2.2.3** 起客戶版為 72 顆：`config::kLedCount=72`、`light::kCount=72`，API 驗證文字由編譯期數量產生（`1..72`／`0..71`／`1..72`）。BLE 建議 ATT MTU 517、單 frame 上限 512 bytes、完整訊息上限 4096 bytes，舊 MTU-247 用戶端仍可運作；HTTP 請求 body 上限同為 4096 bytes。
- 燈光關閉狀態也記住；開機後長按 BOOT 三秒可恢復暖黃預設。

「一開機」指韌體開始執行後儘早點燈，仍有晶片啟動時間；燈光不等待 Wi-Fi 或手機連線。剛調整就斷電、尚未儲存的變更不會保留；以頁面的「已儲存」為準。[Espressif Preferences](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html)提供掉電後保留設定的 NVS 功能。

**供電：**72 顆 WS2812 全白最壞約 60 mA／顆，合計約 4.3 A；請用燈條專用的 USB 5V 電源（建議 5V／5A，不要用 2 A／3 A）並與 ESP32 共地，資料經 74AHCT125 位準轉換。電源線用短而粗的線徑，必要時在中段加電源注入，避免末端壓降變色。不要從開發板的 5V／3V3 腳供應燈條電流。

![燈光設定頁面](docs/images/control-page.png)

## 從這裡開始

1. 閱讀 [硬體接線與材料](docs/hardware.md)，開啟 [SVG 接線圖](hardware/wiring.svg)。
2. 複製 `include/secrets.example.h` 為 `include/secrets.h` 並設定自己的密碼，再按 [燒錄說明](docs/flashing.md)編譯及上傳原始碼。
3. 恢復外接 USB 5V 供電，連上 `Xlightbox`，設定顏色並等待「已儲存」。
4. 按 [驗收清單](docs/validation.md)檢查實際燈光、斷電記憶與手機彈窗。

| 檔案 | 用途 |
|---|---|
| `platformio.ini` | 固定版本、4MB C3 編譯與 USB 設定 |
| `include/config.h` | Wi-Fi 範例設定、GPIO4、72 顆燈、亮度上限 |
| `include/secrets.example.h` | 本機 Wi-Fi 密碼設定範本；`secrets.h` 不提交 Git |
| `src/main.cpp` | LED、NVS、AP、DNS、HTTP API、BOOT 恢復 |
| `src/ble_transport.cpp`、`include/ble_*.h` | BLE 加密服務、分段傳輸、指令驗證 |
| `include/light_model.h`、`light_api.h` | 配色／呼吸／NVS 格式及 JSON 驗證邏輯 |
| `web/index.html` | 全離線設定頁；建置時自動嵌入韌體 |
| `hardware/wiring.svg` | 可放大／列印的接線圖 |
| `hardware/bom.csv`、`netlist.csv` | 採購材料與逐網連接表 |
| `docs/api.md` | API 與運作設計 |
| `docs/openapi.yaml` | 可匯入工具的 OpenAPI 3.0 規格 |
| `docs/ble-api.md`、`docs/android-ble.md` | BLE 協定與 Android 配對／呼叫方式 |
| `docs/android.md`、`examples/android/` | Android 連線、權限、Kotlin 呼叫範例（非完整 APK） |
| `tests/test_ui.py` | 模擬 API 的瀏覽器操作測試 |
| `tests/device_smoke.py` | 連上實板後的 HTTP／DNS／儲存測試 |
| `tests/device_api_v1.py` | 新 API 的實板驗收與完整狀態恢復 |
| `scripts/test_native.py` | 在電腦執行與韌體共用的 C++ 模型／解析器測試 |

公開儲存庫包含原始碼、接線設計、文件與測試。建置後的 `dist/Xlightbox-firmware.zip` 含編譯時使用的 Wi-Fi 密碼，因此留在本機、不提交 Git。`python scripts/package_source.py` 產生的原始碼套件則排除本機密碼與自動產生的網頁 header。

## Captive Portal 的邊界

裝置以 2.4GHz AP、DHCP、UDP/53 DNS 與 HTTP/80 網站運作。DHCP 由 ESP32 SoftAP 提供，DNS 把名稱導到 `192.168.4.1`，常見 HTTP 連線檢查回傳重新導向，提示作業系統開啟登入視窗。AP 不連家用路由器，也不提供網路轉送。

是否自動彈窗由各手機／電腦、已記住的 Wi-Fi、VPN、私人 DNS 與系統設定決定，無法保證每次都彈。未彈出時開啟 **http://192.168.4.1/**；若手機自動離開無網際網路的 Wi-Fi，選擇保留此連線。HTTPS／HSTS 網站不能被無憑證地重新導向，所以不要以既有 HTTPS 網站作為手動入口。

同時最多 4 個 Wi-Fi 用戶端；最後送達的設定生效，閒置頁面約 1.8 秒同步。網頁不另外登入，知道 Wi-Fi 密碼的使用者即可調光。支援同步呼吸與流光；尚未提供 OTA、雲端、RGBW、每顆獨立動畫或網路時間。

## Android／程式控制

韌體 2.0.0 起，App 連上 Xlightbox 後可呼叫 `GET /api/v1/info`、`GET /api/v1/state`、`POST /api/v1/state` 與 `POST /api/v1/save`。所有 72 顆可保持不同顏色並同步呼吸；只改指定 index 不影響其他顆。

```json
{"pixels":[{"index":0,"color":"#FF0000"},{"index":71,"color":"#0000FF"}],"on":true,"brightness":60,"effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100,"curve":"cosine"},"save":"now"}
```

將上述 JSON POST 至 `http://192.168.4.1/api/v1/state`。詳細錯誤格式、保存政策及範例見 [API 文件](docs/api.md)。舊網頁可繼續使用，但操作它會切回整圈同色恆亮，畫面會顯示提示。

BLE 使用相同欄位，包成 `{"op":"set","state":{...}}`，再依 [BLE API](docs/ble-api.md)分段傳送。[Android BLE client](examples/android/XlightboxBleClient.kt)提供相同的 info/state/update/save 方法。BLE 不需手機連裝置 Wi-Fi；兩種方式最後實際套用的更新生效。雙無線共存效能及 Android 配對仍待實機驗收。

## 驗證狀態

2026-12-03 在另一塊 COM4 開發板遇到 AP 已初始化但手機搜尋不到的情況；將 Wi-Fi 發射功率上限由驅動預設 20 dBm 降為 8.5 dBm 後，使用者確認可搜尋、連線並開啟設定頁。目前採用此上限，可於 `include/config.h` 的 `kWifiTxPowerQuarterDbm` 調整；實際使用距離仍需依組裝環境驗證。

2026-11-30 已由 COM3 完成實板燒錄與映像校驗；使用者確認手機自動彈出設定頁、儲存晴藍 25%，並在斷電重開後恢復設定且燈環正常亮藍光。燒錄後曾需手動按 RESET 才啟動 AP。

實際執行結果與尚待驗收項目見 [驗證紀錄](docs/validation.md)。電腦沒有 Wi-Fi 網卡，尚未執行完整 HTTP／DNS 自動測試；不同手機系統與長時間溫升仍待驗證。
