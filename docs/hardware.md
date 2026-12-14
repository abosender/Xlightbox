# 硬體組裝

本設計使用現有 ESP32-C3 SuperMini 與 72 顆 WS2812 RGB 燈條（客戶版）。商品頁未提供完整電路圖或實際 WS2812 修訂版，請以實物的電源、DIN 與 GPIO 絲印核對；不依照片左右位置猜腳位。韌體按常見 4MB Flash SuperMini 建置，燒錄時可從 esptool 輸出核對容量。

## 接線圖與材料

開啟 [接線圖](../hardware/wiring.svg)、[BOM](../hardware/bom.csv)、[完整網路連接表](../hardware/netlist.csv)。採洞洞板／麵包板原型，不需要製作 PCB；這些檔案不包含未驗證的 PCB Gerber 或機構尺寸。

主要額外材料：SN74AHCT125N（DIP-14）、330Ω、10kΩ、1000µF/10V 電解電容、100nF 陶瓷電容、USB 5V 取電線／端子板、5V/5A USB 電源（72 顆最壞約 4.3 A；2 A／3 A 不足）。AHCT125 的 TTL 輸入可接 3.3V，輸出由 5V 供電；不能把普通 74HC125 當成同等替代。依 [TI 資料表](https://www.ti.com/lit/ds/symlink/sn74ahct125.pdf)核對封裝腳位與缺口方向。

| 來源 | 接到 | 說明 |
|---|---|---|
| USB 取電 +5V | SuperMini `5V`、U2 pin 14、燈條 `5V/VCC` | 分支供電，燈條電流不流經開發板 |
| USB 取電 GND | SuperMini GND、U2 pin 7、燈條 GND | 全部共地 |
| SuperMini `4/GPIO4` | U2 pin 2（1A） | 不是排針排列的第 4 隻腳 |
| U2 pin 3（1Y） | 330Ω → 燈條 DIN | 電阻靠近燈條，DOUT 不接 |
| U2 pin 1（/1OE） | GND | 啟用第一通道 |
| GPIO4 | 10kΩ → GND | 重置期間讓資料輸入保持低電位 |
| U2 pins 4、10、13 | +5V | 停用未使用通道 |
| U2 pins 5、9、12 | GND | 未使用輸入不浮接 |
| U2 pins 6、8、11 | 不接 | 未使用輸出 |
| 100nF | U2 pin 14 ↔ pin 7 | 靠近 IC 電源腳 |
| 1000µF/10V | 燈條 +5V ↔ GND | 正極接 +5V，負極條紋端接 GND |

GPIO4 避開 GPIO2/8/9 啟動綁定腳與 GPIO18/19 USB，參見 [ESP32-C3 資料表](https://documentation.espressif.com/esp32-c3_datasheet_en.pdf)。BOOT/GPIO9 只用作既有按鈕輸入。

## USB 供電方式

建議用單一 USB-A 5V 充電器（72 顆燈條建議 5V／5A；2 A／3 A 不足），經取電線／端子板將 5V 與 GND 分配到上述三個負載。若改用 USB-C 取電板，需選已配置 CC 下拉電阻的 5V 受電板；不要選會輸出 9V/12V 的 PD 誘騙模組。用電表先確認取電端實際為 5V 與正確極性。

SuperMini 以 `5V` 腳受電是本組裝前提。先核對實板絲印及供電規格；無法確定此腳功能時先不要送電。不要把 5V 送進 `3V3`，也不要用 3V3 腳帶動燈條。

**燒錄時：拔除外接 5V 及燈條線束，僅將開發板 USB 接電腦。** 燒錄後拔除電腦 USB，再恢復線束及外接 USB 供電。因無此批次 SuperMini 電源隔離電路圖，不讓外接 5V 與電腦 USB 同時存在，並避免資料腳對未供電燈條寄生供電。

不要把 72 顆燈條接在 SuperMini 的 `5V` 腳上供電：全白最壞約 4.3 A，遠超過板子走線與 USB 接頭的安全餘裕，也會讓 Wi-Fi 射頻不穩。燈條請用專用 USB 5V 電源（可與開發板共用同一充電器、各自分支），開發板只提供資料。

## 電流與亮度

採傳統 WS2812 每顆全白最高約 60mA 的保守預算：72 顆最壞約 4.3A。電源建議 5V／5A，另保留 ESP32 Wi-Fi 瞬間電流及線損餘裕；電源線用短而粗的線徑（22 AWG 以下），必要時在第 36 顆附近加電源注入（+5V 與 GND 同時注入），避免末端壓降造成顏色偏暗。實際電流依燈珠修訂版而異，需實測。設計原則參考 [Adafruit 供電說明](https://learn.adafruit.com/adafruit-neopixel-uberguide/powering-neopixels)與[接線建議](https://learn.adafruit.com/adafruit-neopixel-uberguide/best-practices)。

`include/config.h` 的 `kMaxOutput=128` 限制最大 PWM 約 50%；頁面 100% 相當於此上限，預設 45% 約為原始最大 PWM 的 23%。這是輸出限制，不是精密定電流保護。需要全亮時，可在核對供電及溫升後改為 255 並重新編譯。

RGB 暖黃預設 `#FFAA46`，僅模擬暖光觀感，並非校正過的色溫或高演色性白光。螢幕與實際燈珠顏色不同，可在頁面微調。

## 安裝與首次通電

1. 斷電焊接，量測 +5V/GND 無短路，核對電解電容極性、IC 方向、DIN/DOUT。
2. 先單獨燒錄開發板，再按接線圖組裝。資料線盡量短於 20cm；72 顆燈條的電源線要用短而粗的線徑（22 AWG 以下），長距離或高亮時加電源注入。
3. USB 供電後應先亮暖黃，數秒後出現 `Xlightbox`。若燈條不亮，先量測燈條 5V 與共地，再查 DIN、轉換器與 GPIO4。
4. 使用紙／霧面壓克力擴散光時，先以 10–20mm 間距試作，依效果調整；不把導電背面貼在金屬上，保留散熱與天線淨空。
5. 連續點亮 30 分鐘檢查接線、IC、電源、開發板與燈條溫升，並測試 72 顆高亮白光時是否重啟或末端變色。尺寸與固定孔需依實板量測後再決定。

若紅綠顛倒，先測純紅、純綠、純藍，再按燈珠規格將 `src/main.cpp` 的 `NEO_GRB` 改為正確順序；不要透過調色掩蓋錯誤接線／色序。
