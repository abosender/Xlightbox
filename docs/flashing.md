# Xlightbox 燒錄說明

適用：ESP32-C3 SuperMini，4MB Flash，原生 USB。SSID 是 `Xlightbox`；未建立本機設定時，公開範例密碼為 `12345678`。

編譯前，複製 `include/secrets.example.h` 為 `include/secrets.h`，將 `XLIGHTBOX_AP_PASSWORD` 設為自己的 8～63 碼 ASCII 密碼。`secrets.h` 已排除於 Git 與原始碼套件；本機密碼不會隨公開原始碼上傳。修改密碼需重新編譯／燒錄才會套用至裝置。

## 接電腦之前

先拔除外接 5V 電源及燈條線束，再用**可傳資料**的 USB 線把 SuperMini 接到電腦。燈條由自己的 USB 5V 電源供電，不要從開發板供電。不要同時接外部 5V 與電腦 USB；燒錄結束後拔除電腦 USB 再恢復燈條與外部供電。

## Python 環境（venv）

`flash.py` 會用「執行它的那個 Python」去呼叫 `python -m esptool`，所以該環境必須裝好 esptool 4.5.1。建議用獨立 venv，避免污染系統 Python：

Windows（PowerShell）：

```powershell
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install --upgrade pip
python -m pip install esptool==4.5.1
python -m esptool version
```

Linux／macOS：

```bash
python3 -m venv .venv
source .venv/bin/activate
python -m pip install --upgrade pip
python -m pip install esptool==4.5.1
python -m esptool version
```

`python -m esptool version` 要顯示 4.5.1；看到 `No module named esptool` 表示 venv 沒啟用。venv **只需建立一次**，之後每次燒錄只要啟用（`.\.venv\Scripts\Activate.ps1` 或 `source .venv/bin/activate`），不要刪掉資料夾，否則要重新安裝 esptool。之後維持啟用狀態執行 `python flash.py --port COM5`，結束再 `deactivate`。若 PowerShell 阻擋啟用腳本，可先用 `Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass`，或改用 cmd 的 `.venv\Scripts\activate.bat`。已經有 PlatformIO 的 `.venv` 時，直接在裡面 `pip install esptool==4.5.1` 即可；用 `pio run -t upload` 則不需要這步。

## 方法一：PlatformIO 原始碼專案

安裝 VS Code 的 PlatformIO IDE，開啟含 `platformio.ini` 的專案資料夾，選擇 `xlightbox` 環境後 Build，再 Upload。或使用 PlatformIO CLI：

```powershell
pio run
pio device list
pio run -t upload --upload-port COM5
pio device monitor --port COM5 --baud 115200
```

若使用本機 `.venv` 安裝 PlatformIO，可用 `.\.venv\Scripts\pio.exe` 代替 `pio`；公開儲存庫不包含虛擬環境。`COM5` 是範例，請改成實際埠號。只看到 COM1 不代表有偵測到 ESP32；可比較插拔前後的清單。

固定依賴為 PlatformIO Espressif32 6.9.0（Arduino-ESP32 2.0.17）、Adafruit NeoPixel 1.12.3、ArduinoJson 6.21.5 與 NimBLE-Arduino 2.3.6。板型使用 ESP32-C3-DevKitM-1 的 4MB 編譯設定，已設定 SuperMini 原生 USB CDC 與 DIO/40MHz；不是把 DevKitM 的接腳排列當作 SuperMini 接腳排列。

網頁由 `web/index.html` 在建置時嵌入 `include/web_page.h`；**不需要上傳檔案系統**。修改網頁後重新 Build/Upload 即可。不要直接修改自動產生的 header。

## 方法二：直接燒錄已編譯檔

先以 `pio run` 建置，會產生本機 `dist/Xlightbox-firmware.zip`。解壓後在**已啟用 venv** 的終端機執行 `flash.py`；公開儲存庫不附含私人密碼的預編譯檔。解壓該套件，在解壓資料夾開啟終端機：

```powershell
python -m pip install esptool==4.5.1
python flash.py --port COM5
```

燒錄不穩時改用 `python flash.py --port COM5 --baud 115200`。四個映像位置為：

| 位址 | 檔案 |
|---|---|
| `0x0000` | `bootloader.bin` |
| `0x8000` | `partitions.bin` |
| `0xE000` | `boot_app0.bin` |
| `0x10000` | `firmware.bin` |

此配置保留 `0x9000–0xDFFF` 的 NVS 區域，不執行整片擦除，因此使用相同分割區更新時可保留燈光設定。若板子先前裝過不同分割區的程式而造成 NVS 錯誤，才考慮 `python -m esptool --chip esp32c3 --port COM5 erase_flash` 後重燒；**此操作會清除舊設定**。

`SHA256SUMS.txt` 提供二進位檔校驗碼。此套件與韌體含已設定的 Wi-Fi 密碼，不應把它當成沒有憑證的公開範例。

## 無法連線／沒有序列埠

1. 更換資料線、USB 埠，確認系統偵測到 USB Serial/JTAG 裝置。
2. 按住 BOOT，按下並放開 RESET，放開 BOOT，再開始 Upload；也可以按住 BOOT 插入 USB 後放開。
3. 進入下載模式後埠號可能改變，再執行 `pio device list`。
4. Upload 後按一次 RESET。2026-11-30 的 COM3 實板測試中，燒錄器的自動重置沒有讓 AP 出現，手動按 RESET 後正常啟動；若燒錄成功卻看不到 Xlightbox，先做此步驟。程式不會等待序列監視器，因此拔掉電腦改接供電也會啟動。

USB 序列埠保持連線時，可在 115200 baud 傳送 `?` 查詢唯讀 JSON 狀態，包含 AP 初始化狀態、連線數、目前顏色／亮度、儲存狀態與執行時間，以及驅動回報的頻道、隱藏旗標與發射功率上限，不輸出 Wi-Fi 密碼。重啟或改接充電器後埠可能消失，需重新確認實際 COM 埠。2026-12-03 已在 COM4 成功取得回應；欄位說明見 [USB 診斷](api.md#usb-診斷與網路)。

## 初次使用

新版 JSON API 需韌體 2.0.0 起（客戶版目前為 2.2.3，72 顆），燒錄後以 `GET /api/v1/info` 確認版本。既有單色設定會自動遷移；新配色與呼吸參數使用新 NVS key，詳細升降版行為見 [API 文件](api.md#nvs-與升級)。

BLE／Wi-Fi 同時控制需 2.1.0 起，保留原分割區與 state_v2。先前燒入的 2.0.0 不含 BLE；需更新後依 [BLE API](ble-api.md)配對。USB `?` 第三行可查版本及 BLE 初始化／連線／加密狀態。2.2.3 的 72 顆、MTU-517 分段與 v2～v5 NVS 遷移已於實機驗收，見 [驗證紀錄](validation.md)。

2.2.0 起 effect 新增 native `flow`（`tail` 1～72、`curve` 五種）與 breathe `curve`；2.2.1 起尾巴預設 gamma 1.8（head 固定最亮），可用 `effect.gamma` 0.5～3.0 調整。2.2.2 為客戶 30 顆版本；2.2.3 起客戶版為 72 顆（`config::kLedCount=72`、`light::kCount=72`），BLE 建議 MTU 517、單 frame 上限 512 bytes、完整訊息上限 4096 bytes，HTTP body 上限 4096 bytes；舊 MTU-247 用戶端仍可運作。App 偵測到 `effects` 含 `flow` 後會只送一次設定，由板子自行動畫。NVS 仍使用 `state_v2` key，v2／v3／v4（8 顆）與 v5（30 顆）舊資料會自動讀取並在下次保存時升為 237-byte v6（v2～v4 的 LED 8～71、v5 的 LED 30～71 補暖黃 `#FFAA46`）。

接回燈條與 5V 電源後，燈條預設暖黃 `#FFAA46`、亮度 45%。72 顆燈條請接專用 5V／5A 電源並與開發板共地，不要從開發板供電。手機連上有密碼的 `Xlightbox`，開啟彈出的設定頁；未彈出時在瀏覽器輸入 **http://192.168.4.1/**（明確使用 HTTP）。

此 AP 只提供燈光設定，不提供網際網路。手機詢問時選「保持連線／仍然使用此網路」。調整後等畫面顯示「已儲存」再斷電；下次會恢復顏色、亮度和開關狀態。關燈後 Wi-Fi 仍然可用。

開機完成後，長按板上 BOOT 約 3 秒可恢復並保存暖黃預設值；密碼與 SSID 不受影響。請先放開 BOOT 再按住，開機時按住 BOOT 是晶片下載模式，不是恢復功能。
