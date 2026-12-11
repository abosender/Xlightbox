# Xlightbox Control（Android）

QCS8550 / Android 裝置上的 **Xlightbox 燈箱控制 App**。裝置已自動連上 ESP32 的
`Xlightbox` Wi-Fi AP 後，App 直接呼叫板子的 HTTP API v1（`http://192.168.4.1`）
控制 8 顆 WS2812 的顏色、總亮度、電源、呼吸與流光效果。

- 語言：**Java**（無 Kotlin、無 Compose）
- 建置：Gradle 8.13 + Android Gradle Plugin 8.13.1
- `compileSdk 36` / `targetSdk 36` / `minSdk 26`
- 實機驗證：Aida3_YoKai（Android 13, arm64-v8a, 1920x1080 橫向）

## 功能

- 連線狀態列（綠=已連線、紅=未連線），顯示韌體 revision 與 deviceId 前 8 碼。
- 8 顆 LED 以**單一自繪環形 View**呈現（對應實體燈環，非 4×2 格子），一次 invalidate、無 per-frame 配置。
- 8 顆 LED 各自顏色：點環上色塊開 **HSV 色環**（拖曳選色），只改該顆（`pixels`）。
- **隨機七彩**：一鍵產生 8 顆（7 色相 + 重複首色）鮮豔隨機配色。
- **基本顏色**：白/暖白/紅/橙/黃/綠/青/藍/紫/桃紅，點了 8 顆全同色。
- 總亮度滑桿（0–100，放開才送）。
- 開關（`on`，立即儲存）。
- 效果：**恆亮 / 呼吸 / 流光**。
- **呼吸曲線**用下拉選單：Linear、Ease In、Ease Out、Ease In-Out、Cosine；週期 0.5–5 秒（預設 2.0）、最暗/最亮 %（預設 6/100）。
- **流光（彗星）**：頭端最亮、後方尾巴漸暗，沿 0→1→2→… 繞行；每圈 0.5–3 秒（預設 2.0）、Trail length 1–8 顆（預設 3）、Tail gamma 0.5–3.0（預設 1.8）、曲線可選。
- 「重新連線」。
- **Speech**：3 段預錄故事（APK 內建 WAV）→ 韌體 `sound` 包絡，語音與燈光同步；
  **Dynamics** 滑桿調整包絡的閘門／對比／release。無 TTS、無模型檔。
- 右側底部 **API log**：顯示最後 10 筆 GET/POST、effect 數值與 HTTP 狀態/revision；pixels 只記數量，避免洗版。
- 每 1.5 秒輪詢 `GET /api/v1/state` 同步（動畫期間暫停輪詢，避免覆蓋動畫幀）。

## 動畫：韌體 native 優先，舊韌體 fallback

韌體 2.2.0（Xlightbox repo）新增 native `flow` 與 `curve`，`/api/v1/info` 的 `effects` 會包含 `flow`。

- **2.2.0+**：App 只送一次 effect 設定（`tail`、`periodMs`、`curve`，韌體 2.2.1 起含 `gamma`），板子每 20ms 自行動畫；App 不再逐幀呼叫 API，只保留本機 60fps 預覽。App 進入背景時板子持續動畫。改 period/tail/curve/gamma 會保留目前相位；只有切換 effect 或 off→on 才從 0 重啟。
- **2.0.x / 2.1.x**：App 仍以 60fps 預覽 + 約每 60ms 送 pixel frame（`save="none"`）驅動，實測燈光約 13–16fps；進入背景會還原靜態配色。
- 兩種模式的預覽都用單一 `LedRingView` + `Choreographer`，`onDraw` 零配置。

曲線定義（`MainActivity.ease`）：

| 名稱 | 公式 | 感覺 |
|---|---|---|
| 線性 | t | 等速 |
| 緩入 | t² | 先慢後快 |
| 緩出 | 1−(1−t)² | 先快後慢 |
| 緩入緩出 | 二次分段 | 兩端慢、中間快 |
| 餘弦 | (1−cos πt)/2 | 平滑 S 曲線 |

呼吸：`ease(u)` 套在 0→1→0 的三角波上，再映射到最暗–最亮 %。
流光：`head = ease(t) × 8`，尾巴以 `pow(1 − distance/tail, gamma)` 均勻淡出（head 固定最亮，gamma 預設 1.8、可調 0.5–3.0，並隨 native effect 送給韌體），因此自然產生
`012 → 0123 → 01234 → 12345` 的移動。

## 色環套件

使用 [AntonPopoff/android-color-wheel](https://github.com/AntonPopoff/android-color-wheel)：

```groovy
implementation 'com.github.antonpopoff:colorwheel:1.1.13'   // Maven Central, MIT
```

它是 HSV 色環（外圈色相、內圈飽和度，value 固定 1），Java 端以
`colorWheel.setRgb(int)` / `colorWheel.getRgb()` 操作；套用後只改被點的那顆 LED。
（授權：MIT。）

## 語音 → 燈光同步（預錄故事 + 韌體 `sound`）

韌體 **2.2.2** 新增暫存效果 `effect.type="sound"`：App 先在本機把語音算成
亮度包絡（每格 0–100），一次 POST 給板子，板子在 `startDelayMs` 後依 `frameMs`
逐格播放；App 同時用 `AudioTrack` 播同一段語音，8 顆 LED 的音量同步由板子完成，
**不是** per-frame HTTP。

- 音檔：`app/src/main/assets/stories/story_0..2.wav`，共 **3 段**、24 kHz 單聲道
  PCM16，直接跟在 APK 裡。**沒有 TTS、沒有模型檔、不需要 adb push 模型**。
- 波形播放前做峰值正規化到 **0.9**（同一份樣本同時給 AudioTrack 與包絡），
  AudioTrack 音量固定 1.0。
- 包絡（**感知/動態曲線**，非線性）：40 ms 窗（24 kHz → 960 samples）RMS，
  逐格換算 dBFS 後對「地板～天花板」做映射：

  | 步驟 | 公式 |
  |---|---|
  | dB | `db = 20*log10(rms + 1e-9)` |
  | 語音基準 | `speechDb = median(高於 −55 dBFS 的逐格 db)`（穩健中位數，排除停頓） |
  | 相對音量 | `rel = db - speechDb` |
  | 靈敏度 | `k = 0.10 + 0.20*D/100`，`level = 100 / (1 + exp(-k*rel))` |
  | 閘門 | `rel < −18 dB → 0`（小聲段沒有細節，直接暗掉） |
  | 彈道 | attack **12 ms**、release **80 + 80*D/100 ms**（80–160 ms），單極濾波，初值 0 |

  D = **Dynamics** 滑桿（0–100，預設 **60** → k≈0.22）：**只調中段的靈敏度**。
  曲線以「這段語音本身的平均音量」為中心：平均線附近 **每 3 dB 約 15 級**
  （D=0 約 8 級、D=100 約 20 級），所以一般語調的小幅起伏就看得到；
  比平均小很多的段落經 sigmoid 壓向 0（不需要細節），大聲則自然飽和。
  release 維持中等（D=60 約 128 ms），句間空檔平滑收暗而不是硬切。
  輸出仍是 0–100 整數、尾端 3 格歸零、長度上限 400 格（必要時 `frameMs` 加到
  60/80/100 ms），確保 POST body 遠低於 2048 bytes。
  Dynamics 只影響下一次 Speak 的包絡與本機預覽，**不會**單獨送任何 board 請求。

### 使用

右側控制區「Speech (story → sound)」只有 **Speak**、狀態文字與 **Dynamics**：

- 按 **Speak**：隨機挑 `story_0..2.wav` 之一 → 背景執行緒解碼 + 算包絡 → POST
  `{"on":true,"brightness":N,"effect":{"type":"sound","frameMs":40,"levels":[...],
  "minPercent":0,"maxPercent":100,"startDelayMs":150},"save":"none"}` →
  收到 200 後延遲 150 ms 開 `AudioTrack`（PCM_FLOAT、單聲道、24 kHz、MODE_STREAM）。
- 播完（長度 + 300 ms）自動把原本的效果（恆亮／呼吸／流光，含 periodMs/tail/
  gamma/curve 快照）送回去，避免板子停在包絡最後一格。進入背景（`onPause`）
  會停止播音並還原效果。
- API log 會把 `effect.levels` 摘要成 `"levels":N`，不會洗版。
- 音檔缺失／格式不符時按 Speak 會顯示 `Speech failed: …`（不會退回 TTS）。

## 建置

需要 JDK 17 與 Android SDK（`local.properties` 內 `sdk.dir` 指向 SDK）。

```bash
cd XlightboxApp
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
| 端點 | `GET /api/v1/info`、`GET/POST /api/v1/state`、`POST /api/v1/save` |
| 傳輸 | `HttpURLConnection`，connect 3s / read 5s，固定 `Content-Length`，body ≤ 2048 bytes |
| 執行緒 | 單一 `ExecutorService` 序列化請求，結果回主執行緒更新 UI |
| 動畫 | 2.2.0+ 送一次 effect、板子 native 20ms；舊韌體預覽 60fps + 網路約 60ms/frame |
| Cleartext | `res/xml/network_security_config.xml` 僅對 `192.168.4.1` 開放 |
| JSON | Android 內建 `org.json` |

錯誤處理：400/415 顯示 `error.code：message`；503 套用回應 state 並顯示
「已套用、尚未保存」；連線失敗把狀態列轉紅。動畫連續失敗 10 次會停止動畫。

## 尚未包含

- BLE 控制（韌體 2.1.0 有 BLE GATT；本版只做 Wi-Fi HTTP）。
- 動畫在 App 背景持續（需韌體支援，見上）。
- `WifiNetworkSpecifier` 自動連線（目前假設系統已記住並自動連上 AP）。
- OTA、雲端、每顆獨立呼吸相位。

API 規格見相鄰的 `../Xlightbox/docs/api.md` 與 `../Xlightbox/docs/openapi.yaml`。
