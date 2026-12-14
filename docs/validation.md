# 驗證與實板驗收

## 開發環境驗證

日期：2026-11-29。以下項目已實際執行通過；瀏覽器測試使用模擬 API，不能證明 ESP32 上 HTTP、Flash、DNS 或 LED 的實際效果。

| 驗證項目 | 結果 |
|---|---|
| PlatformIO ESP32-C3 release 編譯 | 通過；Arduino-ESP32 2.0.17，NeoPixel 1.12.3 |
| Flash／RAM 用量 | 788,616 / 1,310,720 bytes（60.2%）；39,772 / 327,680 bytes（12.1%） |
| Chromium 手機尺寸載入 | 通過；390px 寬無橫向溢出，讀回保存值 |
| 快捷色與自動保存提示 | 通過 |
| 持續拖曳亮度時的即時更新 | 通過 |
| 慢速連線下快速改值並立即保存 | 通過；最後值保留 |
| 關燈後重新載入頁面 | 通過；恢復關閉及原亮度 |
| 斷線提示與佇列重試 | 通過 |
| 儲存失敗提示、恢復暖黃 | 通過 |
| 其他用戶端修改後閒置頁面同步 | 通過 |
| 初次載入失敗後恢復連線 | 通過；沒有 JavaScript 錯誤 |
| Python 腳本語法 | 通過 |
| 韌體套件 ZIP 完整性、4 個 binary 的 SHA-256 | 通過 |
| 文件本地連結、頁面與 SVG 視覺檢查 | 通過 |

上述為 2026-11-29 的開發環境結果；2026-11-30 已完成下節的實板燒錄與使用者操作驗收。沒有以編譯或模擬測試代替實板結果。

重現指令（在專案根目錄）：

```powershell
.\.venv\Scripts\pio.exe run
.\.venv\Scripts\python.exe tests/test_ui.py
```

新環境可安裝 PlatformIO Core 與 Python Playwright，再執行 `python -m playwright install chromium`。只有瀏覽器測試需要 Playwright，正常編譯與使用韌體不需要。

## 2026-11-30 實板燒錄與驗收

| 項目 | 證據與結果 |
|---|---|
| 燒錄埠與晶片 | COM3；ESP32-C3 revision v0.4；40MHz 晶振 |
| Flash 容量 | esptool 實際偵測為 4MB，XMC embedded Flash |
| 最終韌體編譯 | 通過；Flash 789,184 bytes，RAM 39,780 bytes；含唯讀 USB `?` 診斷 |
| USB 燒錄 | 通過；bootloader、partitions、boot_app0、firmware 四個映像均完成 hash 驗證；未清除 NVS |
| 燒錄後啟動 | 初次自動重置後手機找不到 AP；使用者放開 BOOT、按 RESET 後出現 Xlightbox |
| 密碼連線與 Captive Portal | 使用者確認手機成功連線並自動彈出設定頁；手機型號／OS 未提供 |
| 設定與保存 | 使用者設為晴藍 `#55AAFF`、25%、開啟，按立即儲存並確認成功 |
| 斷電記憶與實際發光 | 使用者依斷電約 5 秒再供電的步驟確認設定恢復，燈環正常亮藍光 |

驗收後保留晴藍、25%、開啟，未改回預設值。首次無有效設定時的預設仍為暖黃 45%。

限制：電腦只有乙太網路介面，未偵測到 Wi-Fi 網卡，因此尚未執行 `tests/device_smoke.py`；手機與燈光結果來自使用者實際操作回報。USB 序列埠未取得診斷回應，重啟後 COM3 未再出現在裝置清單，未據此宣稱序列埠測試通過。其他手機系統、BOOT 長按恢復、高亮溫升及完整 API 邊界測試仍待驗收。

## 2026-11-30 公開原始碼驗證

Wi-Fi 私人密碼移至不提交的 `include/secrets.h`，公開版提供範例值（現行公開範例密碼已改為 `12345678`）。當時以 Git 暫存區匯出不含私人設定與產生檔的全新副本，執行 `pio run` 已通過；Flash 789,184 bytes、RAM 39,780 bytes。此步驟僅編譯，沒有重新燒錄已驗收的實板。

已檢查暫存檔案與重新產生的原始碼 ZIP 不含本機 Wi-Fi 密碼；Git 排除虛擬環境、建置產物、韌體 ZIP、測試輸出與產生的網頁 header。`git diff --cached --check` 通過。

## 2026-12-03 COM4 Wi-Fi 無法被搜尋排查

另一塊 ESP32-C3 revision v0.4、4MB Flash 在 COM4 燒錄成功後，手機無法找到 `Xlightbox`；按 RESET、靠近並重新掃描仍無效。

USB `?` 診斷取得持續增加的執行時間、`apReady=true`、`storageOk=true`；擴充診斷確認 SSID 正確、未隱藏、頻道 6、WPA2、beacon 100ms、AP 位址 `192.168.4.1`。原始驅動回報的功率上限為 `80`（20 dBm）。這些資料只證明軟體／驅動狀態，沒有證明空中訊號正常。

保持 SSID、密碼、頻道及網頁不變，將啟動後的 Wi-Fi 功率上限設為 `34`（8.5 dBm）。使用獨立建置目錄成功編譯（Flash 790,804 bytes、RAM 39,780 bytes），重新燒錄四個映像並通過 hash 驗證；USB 讀回 `txPowerQuarterDbm=34`。

**使用者確認降低功率後，手機已能搜尋、連線並開啟設定頁。** 後續 USB 查詢也讀到變更後的燈光設定，且 `saved=true`、`storageOk=true`。目前保留此功率上限，沒有重設使用者的燈光設定。

結論：降低發射功率在這塊板的當前環境有效；尚未以儀器確認是供電、射頻設計或元件問題，也未量測連線距離或長時間穩定性。這次沒有執行完整 HTTP／DNS 自動測試。

建置期間原 `.pio/build` 產物曾遺失，改用 `.pio/diagnostic-build` 編譯，再以 esptool 直接燒錄 `dist/firmware` 的完整映像；失敗的燒錄嘗試未計為成功。

## 實板網路自動檢查（尚待具備 Wi-Fi 的電腦）

先燒錄、接好電路並將電腦 Wi-Fi 連上 Xlightbox，再執行：

```powershell
python tests/device_smoke.py
```

此測試會暫時變換顏色／亮度／開關並寫入設定，最後嘗試恢復原設定；使用者正在調光時不要同時執行。檢查 Captive Portal HTTP 導向、萬用 DNS、API 格式驗證、邊界值、立即儲存、自動儲存。若中途斷線無法恢復，重新連線後手動設定。

## 2026-12-10 JSON API v1／韌體 2.0.0

已完成主機驗證，新韌體尚未燒錄；先前 COM3／COM4 的驗收不代表新版 API 或呼吸效果已經通過實機測試。

| 項目 | 結果 |
|---|---|
| ESP32-C3 PlatformIO 編譯與韌體封裝 | 通過，使用獨立 `.pio/api-build` 目錄 |
| 共用 C++ 模型與 JSON 驗證器 | 通過逐顆更新、呼吸曲線、開關、亮度限制、時間溢位及保存策略測試 |
| 輸入拒絕與原子更新 | 47 組無效請求通過，拒絕時不改動設定 |
| NVS 格式 | 1,000 組編解碼、336 個單 bit 損壞拒絕、舊格式遷移通過 |
| 網頁相容性 | 10 個 Playwright 情境通過，含 App 模式提示及未保存預覽提示 |
| OpenAPI | 規格與請求範例驗證通過 |
| 實機 HTTP／每顆顏色／呼吸／新版斷電恢復 | 尚未執行；需燒錄後連上裝置 Wi-Fi |
| Android Kotlin 範例 | 未編譯、未真機測試；本機沒有 Android SDK／App Gradle 專案 |

重現主機測試：

```powershell
$env:PLATFORMIO_BUILD_DIR = Join-Path (Get-Location) '.pio\api-build'
.\.venv\Scripts\pio.exe run -e xlightbox
# 原生測試額外需要：python -m pip install ziglang==0.13.0
.\.venv\Scripts\python.exe scripts/test_native.py
.\.venv\Scripts\python.exe tests/test_ui.py
# 規格驗證額外需要：python -m pip install openapi-spec-validator
.\.venv\Scripts\python.exe -m openapi_spec_validator docs/openapi.yaml
```

燒錄後，讓測試電腦連上 Xlightbox，再執行 `python tests/device_api_v1.py`。此測試會暫時改變燈光並寫入 Flash，最後嘗試還原原本完整設定；遇到尚未保存的預覽或儲存異常會先停止。仍需目視確認 0～7 顆的位置、不同顏色及呼吸節奏，並在保存後斷電五秒驗證復原。

## 2026-12-11 BLE／Wi-Fi 共存（韌體 2.1.0）

先前已把密碼更新版 2.0.0 燒入 COM10，四個映像校驗通過；USB 查詢確認 AP 初始化及儲存正常。此結果不涵蓋本次新增 BLE。

2.1.0 主機驗證：

- ESP32-C3 編譯成功，使用 `.pio/ble-build`；固定框架已啟用 Wi-Fi／BLE software coexistence，程式另設編譯檢查。
- 共用燈光模型原生測試通過：47 組無效請求拒絕、呼吸與輸出限制、1,000 組保存編解碼、336 組單 bit 損壞檢查。
- BLE 原生測試通過：MTU 23／185／247／517 對應封包尺寸、2048-byte 邊界、版本／flags／ID／順序／重複／交錯／逾時／溢位拒絕、組包重設及 JSON operation 驗證。
- 舊網頁 10 個 Playwright 情境通過。API state/info 組裝由 HTTP／BLE 共用，HTTP 更新路徑不變。
- OpenAPI 與文件 JSON 範例、Python 語法及 Android Manifest XML 驗證通過。

重現：設定 `$env:PLATFORMIO_BUILD_DIR = Join-Path (Get-Location) '.pio\ble-build'` 後執行 `pio run -e xlightbox`、`python scripts/test_native.py`、`python tests/test_ui.py`。原生測試依賴同上節。

**新版尚未燒錄。Android Kotlin 範例未編譯／未真機執行；本環境沒有 Android SDK／Java。** 原生測試驗證 framing 與參數模型，不能取代 NimBLE 真實連線回呼、配對／加密或 RF 共存驗收。

燒錄後必要驗收：

| 情境 | 預期 |
|---|---|
| USB `?` | firmwareVersion=2.1.0、apReady=true、bleReady=true |
| 第一次 Android 連線 | 系統配對，接受後成功，拒絕／未加密不能控制 |
| 斷線再連、斷電後再連 | bond 可重用，重新訂閱並 get，無舊 fragment 混入 |
| MTU 23 與協商 MTU | info/get、完整 30 色 set 均可重組 |
| 30 顆不同色 + breathe | 顏色正確，共用節奏，500ms／60s 邊界正常 |
| App 斷線 | 呼吸繼續，無逐幀 Flash 寫入 |
| BLE 改、Wi-Fi GET；Wi-Fi 改、BLE get | 兩側讀回同一狀態及 revision |
| Wi-Fi 與 BLE 交替快速操作 | 最後套用者生效，無部分更新／重啟／卡死 |
| Wi-Fi 登入頁與 BLE 同時使用 | AP 不關閉、登入頁仍可用；記錄延遲及距離 |
| 保存 now 後斷電 5 秒 | 配色／亮度／開關／呼吸參數恢復 |
| none 預覽後斷電 | 恢復上次保存值；測試時避免其他控制者啟用保存 |
| 中途斷線／缺片／亂序／超長 | 未完成 request 不套用；重連可正常 get |
| 長時間雙無線壓力 | 至少 30 分鐘，記錄 freeHeap、重啟、延遲、失敗率及供電溫升 |

## 2026-12-14 客戶 30 顆版本（韌體 2.2.2）

本節含主機編譯、原生測試，以及 2026-12-14 在實板（ESP32-C3、韌體 2.2.2）與 Aida3_YoKai（Android 13）上的驗收。

| 項目 | 結果 |
|---|---|
| ESP32-C3 PlatformIO release 編譯 | 通過；Flash 1,007,134 bytes（76.8%），RAM 50,220 bytes（15.3%） |
| `firmware.bin` SHA-256 | `89365aae93b9e23e44a8e3a0666bc8df44f51923c9f3f679ef5f6809f3856121` |
| 共用模型原生測試（系統 c++） | 通過；`test_light`：60 組無效請求、888 組單 bit 損壞、v5 編解碼 round-trip、v2／v3／v4（8 顆）遷移 |
| BLE 原生測試（系統 c++） | 通過；MTU-517 frame 上限（512 bytes，payload 506）與 frame 邊界 |
| 30 顆實機顯示與 API | 通過；`GET /api/v1/state` 回 `ledCount:30`、30 筆 pixels（1,196 bytes），App 1.2 環形 30 格顯示正常 |
| BLE MTU-517 實機連線與分段 | 通過；Android 13 協商 `MTU 517`、RSSI −51 dBm；30 顆 set body 1,060 bytes → 3 frames，回應 `200 rev 3／4` |
| v2／v3／v4 NVS 實機遷移（LED 8～29 補暖黃） | 通過；原 8 顆 `#FF7F00` 保留、8～29 為 `#FFAA46`；breathe 1500 ms／0–100%／cosine、tail 2、gamma 0.7 保留，`saved:true` |

重現（系統 c++，需先 `pio run` 取得 ArduinoJson）：

```bash
g++ -std=c++11 -Wall -Wextra -O0 -Iinclude \
  -I.pio/libdeps/xlightbox/ArduinoJson/src tests/test_light.cpp -o test-results/test-light
./test-results/test-light
g++ -std=c++11 -Wall -Wextra -O0 -Iinclude \
  -I.pio/libdeps/xlightbox/ArduinoJson/src tests/test_ble.cpp -o test-results/test-ble
./test-results/test-ble
```

## 2026-12-14 客戶 72 顆版本（韌體 2.2.3）

本節為 72 顆／4096-byte 訊息版本的實板驗收結果；上節的 30 顆版本內容保留為歷史。

| 項目 | 結果 |
|---|---|
| ESP32-C3 PlatformIO release 編譯 | 通過；Flash 1,007,406 bytes（76.9%），RAM 54,572 bytes（16.7%） |
| `firmware.bin` SHA-256 | `f66ad3e48e2ae1d93e64b5acd8e685761b02affc51902271c794156e8401c6ac` |
| 韌體版本 | 已燒錄 2.2.3；序列埠 `?` 第三行回 `firmwareVersion:"2.2.3"` |
| `GET /api/v1/state` | 通過；2,498 bytes、`ledCount:72`、72 筆 pixels |
| 指定 index 71 | 通過；`POST {"pixels":[{"index":71,...}]}` 接受，index 71 可單獨控制 |
| v5→v6 NVS 遷移 | 通過；LED 0～29 保留原色，LED 30～71 為 `#FFAA46`，`saved:true` |
| BLE MTU-517 分段 | 通過；72 顆 set body 2,362 bytes → 5 frames；get 回應約 2,525 bytes |
| Wi-Fi 72 顆 set | 通過；2,248-byte body → 200、回應 2,497 bytes；App 1.3.1 把 `XlightboxClient` 上限 2048→4096，修正先前 72 顆 Wi-Fi 更新被客戶端拒絕的問題 |
| HTTP body 上限 | 通過；4,637-byte body 回 413 `{"error":{"code":"payload_too_large","message":"JSON body exceeds 4096 bytes"},"applied":false}` |
| 預設值 | 通過；清除 NVS 後開機為暖黃 `#FFAA46`、亮度 45 |

framing、NVS 編解碼與驗證器等主機測試沿用上節的 `scripts/test_native.py` 與 `tests/test_light.cpp`／`tests/test_ble.cpp`，未以主機結果取代上表的實板證據。

## 完整手動驗收表

已確認的項目與證據見上述各節；本表仍保留所有重測步驟，未列於上述各節者尚未完成實板驗證。

| 項目 | 操作 | 預期 |
|---|---|---|
| 首次啟動 | 空白／無有效設定的板子通電 | 在 Wi-Fi 可連前顯示暖黃，72 顆一致 |
| 不連手機 | 只接電源 | 燈持續顯示，不等待連線 |
| 顏色順序 | 依序設純紅／綠／藍 | 實際燈色一致，無亂閃 |
| 調整與保存 | 選色、滑亮度，停止操作 | 即時變色，約 1 秒後保存，稍後頁面顯示已儲存 |
| 冷開機記憶 | 確認已儲存後斷電 5 秒再通電 | 恢復相同顏色、亮度及開關 |
| 關燈記憶 | 關燈儲存再斷電重開 | 燈仍關閉，AP 可連且可開燈 |
| 亮度零 | 亮度 0 後拉高 | 零時不發光，拉高恢復原色 |
| 未儲存斷電 | 剛更改且未確認儲存就斷電 | 可能回復上一次成功儲存值，不宣稱保留未提交值 |
| BOOT 恢復 | 正常開機並放開 BOOT，按住 3 秒 | 恢復暖黃 45% 開啟並保存，SSID／密碼不變 |
| BOOT 短按 | 按住不足 3 秒 | 不恢復設定 |
| Android | 忘記網路再連線／重連 | 系統提示登入；無提示可手動 HTTP 開啟 |
| iPhone/iPad | 忘記網路再連線／重連 | 系統登入視窗可操作；無提示可 Safari HTTP 開啟 |
| Windows | 新連線／重連 | 可見登入提示或以 HTTP 入口開啟 |
| 無網際網路提示 | 系統詢問連線用途 | 選保持連線後可正常設定 |
| 多人設定 | 兩個手機連線改色 | 最後送達設定生效，另一閒置頁面同步 |
| 連線中斷 | 調色時離開 AP 再回來 | 顯示未確認儲存／重試，回復後最新值送達 |
| 供電穩定 | 最大頁面亮度全白，測試 30 分鐘 | 無閃爍重啟，供電電壓／溫升可接受 |

目前已在使用者的手機確認自動彈窗，但不代表所有手機／作業系統皆已驗證；晶片開機時間亦未量測。
