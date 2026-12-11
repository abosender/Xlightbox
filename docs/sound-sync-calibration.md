# 聲音同步校正（sound sync calibration）

`tools/sound_sync_calib.py` 用相機（必要時加麥克風）證明「耳朵聽到的音訊」與「燈環實際亮度」是否對齊。
三個硬體模式加一個無硬體自測：

| 模式 | 量什麼 | 需要的硬體 |
|---|---|---|
| `pulse` | 燈光相對名目時程的延遲／抖動（不碰音訊） | 開發板 + 相機 |
| `envelope` | 燈光亮度 vs App 音樂包絡的保真度（r、lag、RMSE） | 開發板 + 相機 + WAV |
| `av` | 音訊與燈光的時間差（正數＝燈光較晚） | 開發板（或 App）+ 相機 + 麥克風 |
| `--selftest` | 分析管線本身（合成訊號，已知延遲） | 無 |

依賴：`python3`、`numpy`、`opencv-python`；`av` 另需 `arecord`（alsa-utils）。

```bash
pip install numpy opencv-python
python3 tools/sound_sync_calib.py --selftest          # 必須先綠燈
```

## 物理設置

1. 相機對準燈環：整個環落在畫面內、避免過曝，背景越暗越好。
   `--roi x,y,w,h` 可省略，工具會先點亮白燈、再自動挑「最亮 25% 區塊」當 ROI。
2. 傳輸二選一：
   - `--base-url http://192.168.4.1`：主機自己連上 AP `Xlightbox`（密碼 `12345678`），抖動最低，**首選**。
   - `--adb 3be7a082`：主機不在 AP 上，改用 `adb -s <serial> shell curl ...` 代打。可行但時間粗糙（實測 RTT ≈ 150 ms），結果一律標為 approximate。
3. `av` 模式要讓麥克風「聽得到」同一個聲音：手機播放（`--tap-music`）或本機 `aplay`（`--no-tap`，預設會自動播放；`--no-play` 表示自己播）。
4. 曝光：預設自動。要比較多次量測的振幅，建議 `--exposure 60` 鎖手動曝光（V4L2 單位）。
5. 亮度：`pulse` 預設 100、`envelope` 預設 60（避免相機飽和），可用 `--brightness` 覆寫。

## 三種模式怎麼跑、怎麼讀

### `pulse`：時序校正（不需要音訊）

```bash
python3 tools/sound_sync_calib.py pulse --base-url http://192.168.4.1
python3 tools/sound_sync_calib.py pulse --adb 3be7a082 --roi 240,180,160,120
```

送出 `[0]*k + ([100]*k+[0]*k)*N`（預設 k=4、N=6、`frameMs` 60、`startDelayMs` 150），
所以第 m 個邊緣的名目時間是 `t_send + rtt/2 + startDelayMs + (m+1)*k*frameMs`。
工具在 ROI 平均亮度上以遲滯中線交叉抓上升／下降邊緣（次取樣內插），逐邊比對後輸出：

- `offset median`：燈光比名目時程晚多少（正數＝晚）。**這個值包含相機曝光／傳輸延遲**，是「這套量測裝置」的偏差，不是板子單方面的錯。
- `stdev / MAD / IQR`：抖動。`pulse` 只看燈，stdev 大代表傳輸或相機不穩（adb 模式最明顯）。
- `frame clock`：用相鄰上升緣反推的實際 `frameMs`，與名目值比較，可驗證韌體步進。
- `startDelayMs: A -> B`：`B = A - median`（夾在 0..2000）。要讓燈光落在名目時程上就用這個值。
- 判讀門檻：`edges matched` 應接近全滿；ROI `contrast` 太低（< `--min-contrast`，預設 6/255）時工具直接報「no LED signal」並以 exit 2 結束，**不會編造 offset**。

### `envelope`：包絡保真度

```bash
python3 tools/sound_sync_calib.py envelope --adb 3be7a082 --out dist/calib
python3 tools/sound_sync_calib.py envelope --base-url http://192.168.4.1 --wav my.wav --dynamics 60 --release 50
```

包絡演算法逐行移植自 `XlightboxApp/.../SpeechAudio.java` 的音樂路徑（`buildMusicEnvelope`）：
逐格 peak dBFS → 5th/95th 百分位範圍（至少 6 dB）→ gamma `1.15+0.75*dynamics/100`
→ 12 ms attack／`Release` release 單極濾波 → 3 格暗尾 → 400 格上限（超過則 `frameMs` 由 40 升到 60/80/100）
→ 2..98 百分位拉伸到 0..100。程式碼集中在 **`music_envelope()` 上方的「PORTED FROM SpeechAudio.java」區塊**，
Java 端改常數時同步改那裡。

輸出：`envelope-<時間>.csv`、`envelope-<時間>.png` 於 `--out`（預設 `dist/calib/`）。

- `pearson r`：波形相似度。>0.9 很好；0.6~0.9 通常是相機自動曝光或 gamma 差異；<0.6 代表燈光根本沒跟著包絡。
- `best lag`：整段的最佳位移（±`--lag-frames` 格）。**|lag| ≤ 1 格**＝在相機解析度內對齊；超過就代表送出端的 `startDelayMs` 或音訊起播偏差。
- `RMSE`：先做線性擬合再算，單位是 level（0..100）；`rmse normalised` 是佔滿刻度的比例。
- CSV 欄位：`frame, t_ms, level, led_luma, led_level_fit, abs_error`，可直接畫圖或餵回 Excel。
- 注意相機亮度對 level 不是線性的（PWM + `maxOutput`），所以看 `r` 與 `lag` 比看絕對亮度可靠；`led_level_fit` 只是擬合後的視覺對照。

### `av`：音訊 vs 燈光偏移

```bash
# 手機播（App 設定面板的 Music 鈕；工具會自動開面板、找 musicButton、點中心）
python3 tools/sound_sync_calib.py av --adb 3be7a082 --tap-music --duration 6 --audio-device plughw:0,6

# 自己送包絡、本機播同一段 WAV（--no-play 表示自己播）
python3 tools/sound_sync_calib.py av --adb 3be7a082 --no-tap --wav test.wav --duration 6
```

同時錄相機與麥克風（`arecord -f S16_LE -r 24000 -c 1 --period-size 256`），
把麥克風 RMS 包絡與 LED 亮度都放到 `frameMs` 網格上做互相關（步進 `--hop-ms`，預設 2 ms，範圍 ±`--lag-ms`）：

- `offset`：正數＝燈光比聲音晚（light late），負數＝燈光先亮。
- `confidence`：由 peak `r` 與 peak prominence（扣掉 ±3 格後的次高值）決定；`r` 低於 0.2 直接視為「麥克風沒聽到 / 相機沒看到」而失敗。
- `mic start`：ALSA period 造成的起錄時間不確定度（本機 period 10.7 ms → ±7 ms），量的 offset 請以這個誤差帶解讀。
- 建議修正：`startDelayMs_new = startDelayMs - offset`。App 目前固定送 150 ms（`SPEECH_START_DELAY_MS`），改那裡即可；`--no-tap` 則直接改 `--start-delay`。

## 數字怎麼用

- **只有燈光晚／早（`pulse`）**：這是傳輸＋相機的合成延遲。先用同一套裝置重跑一次確認穩定，再決定要不要把 `startDelayMs` 調成工具建議值。跨裝置（換線、換 AP）不要沿用。
- **包絡形狀不像（`envelope` r 低、RMSE 大）**：先排除相機（曝光鎖定、ROI 是否含反光/背景），再調 `Release`：
  - `Release` 越大 → 衰減越慢、尾巴越黏；越小 → 越快變暗、看起來更「粒狀」。
  - 若燈光峰值明顯跟不上鼓點，先降 `release`（10~50 ms），必要時降 `dynamics` 讓 gamma 溫和一點。
  - `lag` 系統性正/負 → 不是 `Release` 的問題，是起播時序，改 `startDelayMs`。
- **音訊與燈光差多少（`av`）**：這是真正餵給使用者的數字。正數（燈晚）→ 減少送出的 `startDelayMs`；負數（燈早）→ 增加。手機音訊路徑本身有 50~200 ms 的輸出延遲，`--tap-music` 量到的 offset 已含它，屬於「實際體驗」；`--no-tap` 量到的則偏「板子 + 本機播放」。

## 已知限制

- **相機 60 fps ≠ 保證**：本機 UVC 相機在 640×480 只給 30 fps（工具會印實際 `fps_measured`），單張取樣量化在 60 fps 是 ±16 ms、30 fps 是 ±33 ms。`pulse` 的邊緣靠中線交叉內插可到次格；`envelope` 的 lag 解析度是 1 格 `frameMs`；`av` 以 2 ms 步進搜尋，實際精度仍受相機取樣率限制。
- **adb 傳輸抖動**：`adb shell curl` 每次啟程程序，RTT 150 ms 上下、抖動數十 ms，`pulse` 的絕對 offset 只能算近似；能連 AP 就用 `--base-url`。
- **手機音訊延遲**：AudioTrack 起播、藍牙耳機、音量都影響 `av`；換裝置要重量。
- **麥克風起錄不確定度**：由 ALSA period 決定（本機 ±7 ms）；`arecord` 啟動失敗或錄到全靜音時工具直接報錯，不會給 offset。
- **相機沒看到燈**：ROI 對比不足、或整段亮度不變，工具一律 exit 2 並提示重試指令；這是刻意設計，避免假數字。
- **本機現況**：`/dev/video0` 目前回傳「相機被占用」的佔位畫面（畫面全黑、只有一個相機圖示），所以硬體量測前要先關掉佔用相機的程式；麥克風要用 `--audio-device plughw:0,6`（DMIC），預設裝置錄到全零。

## 驗證指令

```bash
python3 tools/sound_sync_calib.py --selftest
python3 -m py_compile tools/sound_sync_calib.py
python3 tools/sound_sync_calib.py pulse --base-url http://192.168.4.1
python3 tools/sound_sync_calib.py pulse --adb 3be7a082
```
