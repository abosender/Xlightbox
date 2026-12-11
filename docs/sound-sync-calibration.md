# 聲音同步校正（sound sync calibration）

`tools/sound_sync_calib.py` 用相機（必要時加麥克風）證明「耳朵聽到的音訊」與「燈環實際亮度」是否對齊，
量完再把建議寫回板子。三個量測模式、一個寫入模式，加一個無硬體自測：

| 模式 | 量什麼 | 需要的硬體 |
|---|---|---|
| `pulse` | 燈光相對名目時程的延遲／抖動（不碰音訊） | 開發板 + 相機 |
| `envelope` | 燈光亮度 vs App 音樂包絡的保真度（r、lag、RMSE） | 開發板 + 相機 + WAV |
| `av` | 音訊與燈光的時間差（正數＝燈光較晚） | 開發板（或 App）+ 相機 + 麥克風 |
| `apply` | 把校正值寫進板子（2.3.0+），可 `--reset` | 開發板 |
| `--selftest` | 分析管線本身（合成訊號，已知延遲） | 無 |

`envelope`／`av` 跑完會多印一段「建議」，把量測翻成要調的參數；訊號不合格時它只會說「先改善量測」，
不會給數字。規則、門檻與範例見〈怎麼把量測變成設定〉。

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

輸出：`envelope-<時間>.csv`、`envelope-<時間>.png` 於 `--out`（預設 `dist/calib/`），終端最後多一段「建議」。

- `pearson r`：波形相似度。>0.9 很好；0.6~0.9 通常是相機自動曝光或 gamma 差異；<0.6 代表燈光根本沒跟著包絡。
- `best lag`：整段的最佳位移（±`--lag-frames` 格）。**|lag| ≤ 1 格**＝在相機解析度內對齊；超過就代表送出端的 `startDelayMs` 或音訊起播偏差。
- `RMSE`：先做線性擬合再算，單位是 level（0..100）；`rmse normalised` 是佔滿刻度的比例。
- `contrast slope`：把相機亮度正規化到 0..100 後，對命令 level 做最小平方，斜率 1.00 代表燈光線性跟隨；< 0.8 = 觀測曲線比命令值扁，> 1.25 = 比命令值陡（細節見下一節）。
- `decay ratio`：每個脈衝 90%→20% 衰減時間的「觀測／命令」中位數；> 1 = 燈拖尾，< 1 = 衰減偏快。少於 2 個完整衰減段時顯示「無法判定」，不會猜。
- JSON：`--json` 的 `recommendation` 帶 `gate`、`items`（`param`／`current`／`suggested`／`delta`／`reason`／`evidence`）與 `lines`，可直接餵給腳本。
- CSV 欄位：`frame, t_ms, level, led_luma, led_level_fit, abs_error`，可直接畫圖或餵回 Excel。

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
- `|offset| ≤ 20 ms` 視為已對齊（相機 1 格量化誤差內）；超過就是時序問題，要改 `startDelayMs`，**不是** Dynamics／Release。

## 怎麼把量測變成設定

工具會把量測翻成「建議」行，印在結果最後，並放進 JSON 的 `recommendation`。門檻與程式碼常數同名
（`REC_*`，見 `tools/sound_sync_calib.py` 的 “recommendations” 區塊），改門檻時兩邊一起改。

### 決策表

| 條件（門檻） | 動作 | 為什麼 |
|---|---|---|
| `r < 0.90`、ROI 對比 < `--min-contrast`（預設 6/255）、可用格數 < 20 | **不調任何參數**，先修 ROI／曝光／遮光 | 數字不可信時任何建議都會放大誤差；工具只印「先改善量測」 |
| `contrast slope < 0.80` | `Dynamics + min(20, round((1−slope)×50))`，夾 0–100 | 觀測曲線比命令值扁（中段偏亮／上緣先飽和）→ 提高 gamma 把中段壓暗、重建對比 |
| `contrast slope > 1.25` | `Dynamics − min(20, round((slope−1)×50))`，夾 0–100 | 觀測曲線比命令值陡（中段偏暗）→ 降低 gamma |
| `decay ratio > 1.18`（且脈衝間 IQR ≤ 0.35） | `Release × (1/ratio)`，單次步進上限 ±40 ms，夾 10–200 | 燈拖尾（觀測衰減比命令慢）→ 縮短 release |
| `decay ratio < 0.85`（且 IQR ≤ 0.35） | `Release × (1/ratio)`，單次步進上限 ±40 ms | 衰減偏快 → 拉長 release |
| 完整衰減段 < 2 或 IQR > 0.35 | **不動 Release** | 解析度不足，寧可維持現值 |
| 全部在範圍內（slope 0.80–1.25、decay 0.85–1.18） | 「維持 Dynamics 18、Release 50」 | 量測在容許範圍 |
| `av` `abs(offset) ≤ 20 ms` | 不動 | 相機 1 格量化誤差內，無法分辨 |
| `av` `abs(offset) > 20 ms` | 改 `startDelayMs`（`−offset`），並用 `pulse` 複驗 | Dynamics／Release **不會**修正時序 |

一次執行最多給一個 Dynamics 步進與一個 Release 步進，Release 單次最多 ±40 ms，避免單一壞畫面造成大幅跳動。

`pulse` 量到的 offset 是「傳輸＋相機」的合成延遲，跟 `envelope`／`av` 的建議分開看：它只適合用來
（a）確認同一套裝置重跑是否穩定、（b）反推實際 `frameMs`。要改 `startDelayMs` 請以 `av` 的 offset 為準，
換線、換 AP、換相機之後不要沿用舊值。

### 範例

量測結果：`r 0.97`、`contrast slope 0.74`、`decay ratio 1.47`、`IQR 0.08`（`Release` 目前 50 ms、`Dynamics` 18）：

```text
建議：Dynamics 18 → 31（觀測對比 slope 0.74，亮度範圍比命令值窄）
建議：Release 50 → 34 ms（觀測衰減比命令慢 1.47×，燈拖尾）
```

算法：Release 步進 = `50 × (1/1.47) ≈ 34`；Dynamics 步進 = `round((1−0.74)×50) = 13 → 31`（上限 20）。
套用後重跑 `envelope`，目標是 `r ≥ 0.95`、`|lag| ≤ 1 格`、RMSE 比上一次低。

### 迭代迴路

```text
量測（envelope，固定 ROI／曝光／亮度） → 套用建議（一次一個參數） → 重跑 envelope
  目標：r ≥ 0.95、|lag| ≤ 1 frame、RMSE 下降、建議變成「維持」
```

- 每次只改一個參數，才知道是誰的效果；工具本身也只給單步建議。
- 建議可以直接交給板子（見下一節的 `envelope --apply`），App 的 Sound 面板會顯示同一組值（唯讀）。
- 同一支相機、同一曝光、同一 `--brightness` 才可比；換了就重新建立基準。
- 若 `r` 一直上不去，先解決量測（ROI 是否含反光、相機是否過曝、`--exposure` 是否鎖定），不要繼續盲調參數。

### 重要警告

**Dynamics／Release 只影響包絡形狀，不會修正音訊時序。** 聲音與燈光的時間差看 `pulse`／`av`：
`av` 的 `|offset| > 20 ms` 就是時序偏差，要改送出的 `startDelayMs`（App 寫死 150 ms，
`SPEECH_START_DELAY_MS`；`--no-tap` 則改 `--start-delay`），改 D/R 只會讓波形更像或更不像，時間差不會動。

### 這些建議不能下什麼結論

- **相機解析度**：30 fps 時單張 ±33 ms，`av` 的 20 ms 容許帶已經是極限；60 fps 才勉強到 ±16 ms。
- **飽和**：相機過曝或燈條 `maxOutput` 觸頂時，`slope` 會偏離但加大 Dynamics／Release 也救不回來，要先降 `--brightness` 或改曝光。
- **整體亮度範圍壓縮**：相機增益未知，觀測端做了 2–98 百分位正規化，所以「整段均勻變窄」會被吸收；`slope` 只反映曲線形狀（中段相對兩端的位置）。
- **Release 的衰減比**主要反映相機／曝光的動態；量不到 2 個完整衰減段時工具寧可說「無法判定」，也不會給方向。
- **手機音訊延遲**（AudioTrack 起播、藍牙）會整段平移 `av` 的 offset；換手機或耳機要重量。

## 套用校正值（firmware ≥ 2.3.0）

`Dynamics`／`Release` 由板子保存，App 只顯示（唯讀）。工具用兩個端點讀寫：

| Method | 路徑 | 用途 |
|---|---|---|
| `GET` | `/api/v1/calibration` | `{"apiVersion":1,"dynamics":18,"releaseMs":50,"calibrated":false}` |
| `POST` | `/api/v1/calibration` | `{"dynamics":24,"releaseMs":34}`（兩個都可省略，至少一個）或 `{"reset":true}` |

`/api/v1/info` 的 `sound.calibration` 帶同樣三個欄位。

### 前置條件

**韌體必須 ≥ 2.3.0。** 舊韌體對 `/api/v1/calibration` 回 404；工具會直接說
「board firmware 2.2.3 is older than 2.3.0 … Nothing was applied.」並以 **exit 5** 結束，
不會假裝成功。2.3.0 尚未燒錄時，`envelope` 仍可量測，但 `--apply` 會失敗，建議改用手動設定。

### 指令

```bash
# 寫入（兩者都可單獨給；先 GET → POST → 再 GET 驗證）
python3 tools/sound_sync_calib.py apply --adb 3be7a082 --dynamics 24 --release 34
python3 tools/sound_sync_calib.py apply --base-url http://192.168.4.1 --dynamics 24

# 清除（calibrated 回到 false；不能和 --dynamics/--release 併用）
python3 tools/sound_sync_calib.py apply --adb 3be7a082 --reset

# 量測完直接套用建議（品質門檻未通過時拒絕，exit 3，且不送出任何值）
python3 tools/sound_sync_calib.py envelope --adb 3be7a082 --out dist/calib --apply
```

`apply` 的輸出是 before → after 表，read-back 與請求不符時以 **exit 6** 結束：

```text
mode        : apply (GET/POST /api/v1/calibration)
transport   : adb
board       : 68:EE:8F:92:FA:85 firmware 2.3.0
requested   : {"dynamics": 24, "releaseMs": 34}

param        before     after
dynamics     18         24
releaseMs    50         34
calibrated   false      true

verdict     : read-back matches (GET 驗證通過)
```

`envelope --apply` 成功時多一行：

```text
已套用 → GET 驗證: dynamics=24 releaseMs=34 calibrated=true
```

`--apply` 使用板子目前的校正值當基準（`GET /api/v1/calibration`），只有在讀不到時才退回
`--dynamics`／`--release` 參數或預設 18／50；JSON 的 `baseline` 會標明來源（`board`／`args`／`defaults`）。

### 驗證迴路

1. `envelope --apply`（或 `apply --dynamics … --release …`）。
2. 看 read-back 那行：`calibrated=true`，且數值與請求一致；不一致就是 exit 6，不要忽略。
3. 手機重開 Xlightbox App → Sound 面板：應顯示「已校正」與同一組 Dynamics／Release（唯讀）。
4. 用同一 ROI／曝光／`--brightness` 重跑 `envelope`，確認 `r ≥ 0.95`、`|lag| ≤ 1 格`、RMSE 下降；
   若建議變成「維持」，表示這組值已在容許範圍。
5. 要回到出廠預設就 `apply --reset`，再回 App 確認顯示「未校正」、18／50。

### Exit codes

| code | 意義 |
|---|---|
| 0 | 成功（量測完成／校正已寫入且 read-back 一致） |
| 2 | 相機／麥克風沒有可用訊號，未產生數字 |
| 3 | 參數錯誤，或 `--apply` 因品質門檻未通過而拒絕 |
| 4 | 板子／adb 連不上 |
| 5 | 韌體 < 2.3.0，`/api/v1/calibration` 是 404，未寫入 |
| 6 | POST 被接受但 GET read-back 與請求不符 |

## 已知限制

- **相機 60 fps ≠ 保證**：本機 UVC 相機在 640×480 只給 30 fps（工具會印實際 `fps_measured`），單張取樣量化在 60 fps 是 ±16 ms、30 fps 是 ±33 ms。`pulse` 的邊緣靠中線交叉內插可到次格；`envelope` 的 lag 解析度是 1 格 `frameMs`；`av` 以 2 ms 步進搜尋，實際精度仍受相機取樣率限制。
- **adb 傳輸抖動**：`adb shell curl` 每次啟程程序，RTT 150 ms 上下、抖動數十 ms，`pulse` 的絕對 offset 只能算近似；能連 AP 就用 `--base-url`。
- **手機音訊延遲**：AudioTrack 起播、藍牙耳機、音量都影響 `av`；換裝置要重量。
- **麥克風起錄不確定度**：由 ALSA period 決定（本機 ±7 ms）；`arecord` 啟動失敗或錄到全靜音時工具直接報錯，不會給 offset。
- **相機沒看到燈**：ROI 對比不足、或整段亮度不變，工具一律 exit 2 並提示重試指令；這是刻意設計，避免假數字。
- **建議有前置門檻**：只有 `r ≥ 0.90`、可用格數 ≥ 20、ROI 對比足夠時才會出現 Dynamics／Release 建議；訊號不足時只印「先改善量測（ROI／曝光／遮光）」，並以 exit 2 結束，不會給數字。
- **校正值只在 2.3.0+ 的板子上**：App 的 Sound 面板是唯讀顯示；舊韌體（含 2.2.3）沒有 `/api/v1/calibration`，`apply` 一律 exit 5。板子重開仍會保留校正值，`apply --reset` 才會回到 18／50 且 `calibrated=false`。
- **本機現況**：`/dev/video0` 目前回傳「相機被占用」的佔位畫面（畫面全黑、只有一個相機圖示），所以硬體量測前要先關掉佔用相機的程式；麥克風要用 `--audio-device plughw:0,6`（DMIC），預設裝置錄到全零。

## 驗證指令

```bash
python3 tools/sound_sync_calib.py --selftest
python3 -m py_compile tools/sound_sync_calib.py
python3 tools/sound_sync_calib.py pulse --base-url http://192.168.4.1
python3 tools/sound_sync_calib.py pulse --adb 3be7a082
python3 tools/sound_sync_calib.py envelope --adb 3be7a082 --out dist/calib
python3 tools/sound_sync_calib.py apply --adb 3be7a082 --dynamics 18 --release 50   # 2.2.3: 應 exit 5
```
