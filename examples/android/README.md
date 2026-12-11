# Xlightbox Control（Android）

QCS8550 / Android 裝置上的 **Xlightbox 燈箱控制 App**。裝置已自動連上 ESP32 的
`Xlightbox` Wi-Fi AP 後，App 直接呼叫板子的 HTTP API v1（`http://192.168.4.1`）
控制 8 顆 WS2812 的顏色、總亮度、電源、呼吸、流光與語音／音樂同步。Sound 是 Effect 的第四個模式（Solid／Breathe／Flow／Sound），選到它才展開 Sound sync 面板（Speak、Music test，以及韌體回報的 **唯讀** Dynamics／Release）。

- 語言：**Java**（無 Kotlin、無 Compose）
- 建置：Gradle 8.13 + Android Gradle Plugin 8.13.1
- `compileSdk 36` / `targetSdk 36` / `minSdk 26`
- 實機驗證：Aida3_YoKai（Android 13, arm64-v8a, 1920x1080 橫向）

![Xlightbox Control 主畫面](screenshots/app-main.png)

主畫面：左側是 8 顆 LED 環形預覽與基本色，右側是亮度、電源與效果（Solid／Breathe／Flow）；上方狀態列顯示連線結果與 `rev · fw · deviceId`。

> **唯一維護來源**：這個目錄（`Xlightbox/examples/android`）就是 App 的正式原始碼，建置與修改都在此進行。先前的獨立 repo `XlightboxApp` 已封存於 commit `63589df`，不再更新。

## 功能

- 連線狀態列（綠=已連線、紅=未連線），顯示 **`rev · fw · deviceId`**；`rev` 是板子 state revision，`fw` 來自 `/api/v1/info`。
- 8 顆 LED 以**單一自繪環形 View**呈現（對應實體燈環，非 4×2 格子），一次 invalidate、無 per-frame 配置。
- 8 顆 LED 各自顏色：點環上色塊開 **HSV 色環**（拖曳選色），只改該顆（`pixels`）。
- **隨機七彩**：一鍵產生 8 顆（7 色相 + 重複首色）鮮豔隨機配色。
- **基本顏色**：白/暖白/紅/橙/黃/綠/青/藍/紫/桃紅，點了 8 顆全同色。
- 總亮度滑桿（0–100，放開才送）。
- 開關（`on`，立即儲存）。
- 效果：**恆亮 / 呼吸 / 流光**。
- **呼吸曲線**用下拉選單：Linear、Ease In、Ease Out、Ease In-Out、Cosine；週期 0.5–5 秒（預設 **1.5**）、最暗/最亮 %（預設 **0/100**）、曲線預設 **Cosine**。
- **流光（彗星）**：頭端最亮、後方尾巴漸暗，沿 0→1→2→… 繞行；每圈 0.5–5 秒（預設 **1.0**）、Trail length 1–8 顆（預設 **4**）、Tail gamma 0.5–3.0（預設 **0.9**）、曲線預設 **Linear**。
- 「重新連線」。
- **Sound sync 面板**：Effect 選 **Sound** 時展開，內含 **Speak**、**Music test**、校正狀態與 **唯讀**的 Dynamics／Release。這兩個值由板子的 `GET /api/v1/calibration` 提供（`calibration tool` 量測後寫入），App 不提供手動調整；未校正時顯示警告並用預設 18／50。選 Sound 只切換面板，**不會**送 effect 給板子。
- **Speech／Music**：3 段預錄故事（APK 內建 WAV）+ **Music test**（《The Entertainer》20 秒，公有領域）→ 韌體 `sound` 包絡，語音／音樂與燈光同步。無 TTS、無模型檔、不需要 adb push。
- 包絡會**正規化到 0–100**，暗音與重音的亮度落差明顯；播放結束後以約 **1.2 秒漸亮**回到播放前的效果與亮度，再繼續原本的動畫。
- 右側底部 **API log**：預設隱藏，勾選 **Show API log** 才顯示；固定 footer、深色面板、自動捲到最新。顯示最後 10 筆 GET/POST、effect 數值與 HTTP 狀態/revision；pixels/levels 只記數量，避免洗版。
- 每 1.5 秒輪詢 `GET /api/v1/state` 同步（動畫期間暫停輪詢，避免覆蓋動畫幀）。

## 動畫：韌體 native 優先，舊韌體 fallback

韌體 2.2.0（Xlightbox repo）新增 native `flow` 與 `curve`，`/api/v1/info` 的 `effects` 會包含 `flow`。

- **2.2.0+**：App 只送一次 effect 設定（`tail`、`periodMs`、`curve`，韌體 2.2.1 起含 `gamma`），板子每 20ms 自行動畫；App 不再逐幀呼叫 API，只保留本機 60fps 預覽。App 進入背景時板子持續動畫。改 period/tail/curve/gamma 會保留目前相位；只有切換 effect 或 off→on 才從 0 重啟。
- **2.0.x / 2.1.x**：App 仍以 60fps 預覽 + 約每 60ms 送 pixel frame（`save="none"`）驅動，實測燈光約 13–16fps；進入背景會還原靜態配色。
- 兩種模式的預覽都用單一 `LedRingView` + `Choreographer`，`onDraw` 零配置。

曲線定義（`MainActivity.ease`，cubic）：

| 名稱 | 公式 | 感覺 |
|---|---|---|
| 線性 | t | 等速 |
| 緩入 | t³ | 先慢後快 |
| 緩出 | 1−(1−t)³ | 先快後慢 |
| 緩入緩出 | t<0.5 ? 4t³ : 1−4(1−t)³ | 兩端慢、中間快 |
| 餘弦 | (1−cos πt)/2 | 平滑 S 曲線 |

呼吸：`ease(u)` 套在 0→1→0 的三角波上，再映射到最暗–最亮 %。
流光：`head = ease(t) × 8`，尾巴以 `pow(1 − distance/tail, gamma)` 均勻淡出（head 固定最亮，gamma 預設 0.9、可調 0.5–3.0，並隨 native effect 送給韌體），因此自然產生
`012 → 0123 → 01234 → 12345` 的移動。

## 色環套件

使用 [AntonPopoff/android-color-wheel](https://github.com/AntonPopoff/android-color-wheel)：

```groovy
implementation 'com.github.antonpopoff:colorwheel:1.1.13'   // Maven Central, MIT
```

它是 HSV 色環（外圈色相、內圈飽和度，value 固定 1），Java 端以
`colorWheel.setRgb(int)` / `colorWheel.getRgb()` 操作；套用後只改被點的那顆 LED。
（授權：MIT。）

## 語音／音樂 → 燈光同步（預錄 + 韌體 `sound`）

韌體 **2.2.2** 新增暫存效果 `effect.type="sound"`：App 先在本機把音訊算成
亮度包絡（每格 0–100），一次 POST 給板子，板子在 `startDelayMs` 後依 `frameMs`
逐格播放；App 同時用 `AudioTrack` 播同一段音訊，8 顆 LED 的音量同步由板子完成，
**不是** per-frame HTTP。

![Sound sync 面板：Speak、Music test、Dynamics、Release](screenshots/app-sound-panel.png)

- 音檔：`app/src/main/assets/stories/story_0..2.wav`（3 段故事）與
  `app/src/main/assets/music/test_song.wav`（《The Entertainer》20 秒，Scott Joplin，公有領域），
  皆 24 kHz 單聲道 PCM16。**沒有 TTS、沒有模型檔、不需要 adb push 模型**。
- 波形播放前做峰值正規化到 **0.9**（同一份樣本同時給 AudioTrack 與包絡），
  AudioTrack 音量固定 1.0。
- **語音／故事包絡**（相對平均音量）：
  40 ms 窗 RMS → dBFS；`speechDb = median(高於 −55 dBFS 的逐格 db)`；
  `rel = db − speechDb`；`k = 0.10 + 0.20*D/100`；`level = 100/(1+exp(−k*rel))`；
  `rel < −18 dB → 0`；attack 12 ms、release 用板子校正值的 **Release**（10–200 ms）；
  尾端 3 格歸零、400 格上限（必要時 `frameMs` 加到 60/80/100 ms）。
- **音樂包絡**（peak/動態範圍）：
  每格 peak（非 RMS）→ dBFS；取 **5–95 百分位** 當動態範圍（至少 6 dB）；
  `x = clamp((peakDb − lo)/(hi − lo), 0, 1)`；`gamma = 1.15 + 0.75*D/100`；
  `level = 100*x^gamma`；attack 12 ms、release 同樣用板子校正值的 Release；
  同樣 3 格尾端、400 格上限。這讓鋼琴的暗音更暗、重音打到 100，不會一直停在 50。
- **正規化**：兩條路徑算完後，以 2–98 百分位映射到 **0–100**（間距不足時改用最大／最小值，靜音格保持 0），
  所以同一段音訊一定用得到 0 與 100，不會擠在中間亮度。
- **Dynamics**（0–100）與 **Release**（10–200 ms）**存在板子上**（韌體 2.3.0 的 `GET/POST /api/v1/calibration`，NVS 保存），由 `tools/sound_sync_calib.py` 量測後寫入；App 只讀取顯示，滑桿灰化不可拖動。
- 校正狀態：`已校正 · Dynamics 24 · Release 34 ms`（綠字）或 `未校正 · 使用預設 18 / 50 ms — 請執行 calibration tool`（警示色）。未校正仍可播放。
- 兩者只影響本機算出的包絡，**不會**單獨送 sound 之外的請求。

### 使用

Effect 選 **Sound** 後，下方面板有 **Speak**、**Music test**、狀態文字、校正狀態與唯讀的 **Dynamics**／**Release**：

- 按 **Speak**：隨機挑 `story_0..2.wav` 之一 → 背景解碼 + 算包絡 → POST
  `{"on":true,"brightness":N,"effect":{"type":"sound","frameMs":40,"levels":[...],
  "minPercent":0,"maxPercent":100,"startDelayMs":150},"save":"none"}` →
  收到 200 後延遲 150 ms 開 `AudioTrack`（PCM_FLOAT、單聲道、24 kHz、MODE_STREAM）。
- 按 **Music test**：播放 `music/test_song.wav`，走同一條聲音包絡／播放／還原流程；
  狀態顯示 `20.0 s · 334 levels`（frameMs 自動升到 60），API log 記 `MUSIC "The Entertainer"`。
- 播完（長度 + 300 ms）先送亮度 0 的原本效果，再以 10 段、每段 120 ms 漸亮回快照亮度，
  最後停在原本的效果（恆亮／呼吸／流光，含 periodMs/tail/gamma/curve），避免板子停在包絡最後一格。
  進入背景（`onPause`）會停止播音並**立即**還原，不會留在全暗。
  還原完成後，Effect 單選會自動切回該效果（Solid／Breathe／Flow），面板也跟著切換。
- API log 會把 `effect.levels` 摘要成 `"levels":N`；需要完整 JSON 時看
  `adb logcat -s XlightboxApi`（`POST <bytes>B <json>`）。
- 音檔缺失／格式不符時會顯示 `Speech failed: …`（不會退回 TTS）。

![API log](screenshots/app-api-log.png)

API log 固定在右側底部、預設隱藏；圖中為 Music test 播放中的 `sound` POST 摘要（`levels` 只顯示數量）。

### 校正 Dynamics／Release

這兩個值存在板子上（韌體 2.3.0 的 `GET/POST /api/v1/calibration`），由校正工具量測後寫入；App 只讀取顯示：

```bash
cd ../Xlightbox
python3 tools/sound_sync_calib.py --selftest
python3 tools/sound_sync_calib.py envelope --adb 3be7a082 --out dist/calib --apply
# 或直接指定，reset 回預設
python3 tools/sound_sync_calib.py apply --adb 3be7a082 --dynamics 24 --release 34
python3 tools/sound_sync_calib.py apply --adb 3be7a082 --reset
```

量測設定、判讀與建議值的決策表見 `../../docs/sound-sync-calibration.md`。

## 建置

需要 JDK 17 與 Android SDK（`local.properties` 內 `sdk.dir` 指向 SDK）。

```bash
# 從 Xlightbox repo 根目錄
cd examples/android
export ANDROID_HOME=$HOME/Android/Sdk   # 或改 local.properties
./gradlew assembleDebug
# APK: app/build/outputs/apk/debug/app-debug.apk
```

## 安裝到裝置（USB-C adb）

```bash
adb devices
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell am start -n com.xlightbox.control/.MainActivity
```

App 不會主動連 Wi-Fi；前提是裝置已加入 `Xlightbox` AP（本機 IP `192.168.4.2`，
板子 `192.168.4.1`）。可用 `adb shell ping -c1 192.168.4.1` 先確認。

## 通訊與設計重點

| 項目 | 值 |
|---|---|
| Base URL | `http://192.168.4.1`（寫死，透過已連線的 AP 路由） |
| 端點 | `GET /api/v1/info`、`GET/POST /api/v1/state`、`POST /api/v1/save`、`GET /api/v1/calibration` |
| 傳輸 | `HttpURLConnection`，connect 3s / read 5s，固定 `Content-Length`，body ≤ 2048 bytes |
| 執行緒 | 單一 `ExecutorService` 序列化請求，結果回主執行緒更新 UI |
| 動畫 | 2.2.0+ 送一次 effect、板子 native 20ms；舊韌體預覽 60fps + 網路約 60ms/frame |
| Cleartext | `res/xml/network_security_config.xml` 僅對 `192.168.4.1` 開放 |
| JSON | Android 內建 `org.json` |

錯誤處理：400/415 顯示 `error.code：message`；503 套用回應 state 並顯示
「已套用、尚未保存」；連線失敗把狀態列轉紅。動畫連續失敗 10 次會停止動畫。

## 尚未包含

- BLE 控制（韌體 2.1.0 有 BLE GATT；本版只做 Wi-Fi HTTP）。
- `WifiNetworkSpecifier` 自動連線（目前假設系統已記住並自動連上 AP）。
- OTA、雲端、每顆獨立呼吸相位。

API 規格見 `../../docs/api.md` 與 `../../docs/openapi.yaml`。
