# Android App 整合

本專案提供完整 Android App「Xlightbox Control」（[`examples/android/`](../examples/android/README.md)，Java），以及 HTTP API 說明。API 見 [api.md](api.md)，機器規格見 [OpenAPI](openapi.yaml)。

韌體 2.1.0 起也可使用 [Android BLE client](android-ble.md)，無需連上裝置 Wi-Fi。Wi-Fi 與 BLE 同時啟用，兩種傳輸共用逐顆配色、效果及保存狀態；本頁說明 HTTP 路徑。

## 流程

1. 取得必要權限，連上 `Xlightbox` Wi-Fi。
2. 取得對應 Android `Network`，建立 `XlightboxClient(network)`。
3. 呼叫 info 確認 `apiVersion=1`、`ledCount=8`；404 代表可能是舊韌體。多台同名裝置用 `deviceId` 確認目標。
4. GET 完整 state 後顯示 8 個色塊、總亮度、開關與呼吸參數。
5. 拖曳時合併最新值（建議約 100ms、最多一個在途請求），用 `save=none`；放開後以 `save=now` 提交。
6. 以 `saved=true` 顯示保存成功。斷線／逾時後重新 GET，不假定裝置沒有套用。

呼吸由裝置執行，不需要 App 背景服務逐幀送色。離開控制畫面可停止輪詢，結束控制 session 時釋放 Wi-Fi request；背景持續控制需另依 App 生命週期及 Android 限制設計。

## 程式檔案

- [`examples/android/`](../examples/android/README.md)：完整 Android App 專案（Java、Gradle、Android Studio）。
- `app/src/main/java/com/xlightbox/control/XlightboxClient.java`：HTTP／JSON／timeout、整圈／逐顆／效果／保存。
- `app/src/main/java/com/xlightbox/control/MainActivity.java`：控制面板、API log、原生 flow/breathe、speech/music sound sync。
- `app/src/main/AndroidManifest.xml`、`app/src/main/res/xml/network_security_config.xml`：權限與 `192.168.4.1` cleartext。
- [`examples/android/README.md`](../examples/android/README.md)：建置、安裝、API／動畫／語音說明。

完整 App 假設手機已加入 `Xlightbox` AP（既有設定），直接連 `192.168.4.1`。本專案已在 QCS8550 / Android 13 編譯、安裝與實機驗證（API log、原生 flow/breathe、sound sync）；詳見 [validation.md](validation.md)。

## 網路選擇與呼叫

完整 App 假設手機已加入 `Xlightbox` AP（既有設定），直接連 `192.168.4.1`，未在 App 內啟動 Wi-Fi request。以下 Kotlin 片段保留作為「需要由 App 自動加入 Wi-Fi」的整合範例（`XlightboxNetwork` 為範例類別名，不在本專案原始碼中）。Xlightbox 無網際網路，Android 可能仍以行動網路作預設路由；此模式用 `WifiNetworkSpecifier` 指定 SSID／WPA2 密碼、移除 INTERNET capability 要求，取得 `onAvailable` 的 Network，再以 **`network.openConnection(...)`** 傳 API，避免誤走行動網路。系統可能要求使用者同意連線，App 不能跳過。使用完需 unregister callback，參考 [Android Wi-Fi Network Request API](https://developer.android.com/develop/connectivity/wifi/wifi-bootstrap)。

```kotlin
// Activity/Fragment owns the session; request runtime permissions first.
val session = XlightboxNetwork(applicationContext)
session.connect(
    password = passwordEnteredByUser,
    onConnected = { network ->
        val client = XlightboxClient(network)
        lifecycleScope.launch {
            try {
                check(client.info().getInt("apiVersion") == 1)
                client.setSolid("#FFAA46", 40, SavePolicy.NOW)
                client.setPixels(mapOf(0 to "#FF0000", 3 to "#00FF00", 7 to "#0000FF"))
                val state = client.breathe(periodMs = 4000, minPercent = 10, maxPercent = 100)
                // Render state, including saved/storageOk.
            } catch (error: XlightboxHttpException) {
                // 503 with applied=true means light changed, but saving failed.
            } catch (error: java.io.IOException) {
                // Show disconnected state; reconnect and GET state.
            }
        }
    },
    onLost = { _ -> /* Dispatch disconnected UI to main thread; stop requests. */ },
    onUnavailable = { /* Denied/unavailable: offer retry or manual Wi-Fi setup. */ }
)
// session.close() on the main thread when the control session ends.
```

密碼由使用者輸入，不把私人密碼寫死在公開 App 程式。Network callbacks 不在 UI thread，UI 更新須切回主執行緒。Client 已用 Dispatchers.IO 及 mutex 避免 UI thread 網路操作／同一 client 並行請求；UI 仍須合併滑桿事件，不能將每個事件排成無限佇列。

## 權限與 HTTP

`INTERNET` 與 `ACCESS_NETWORK_STATE` 是一般權限。完整 App 的 Wi-Fi／網路權限見 `app/src/main/AndroidManifest.xml`；只讓使用者手動連線時，可依使用的 API 移除不需要的管理權限。參考 [Android 網路操作](https://developer.android.com/develop/connectivity/network-ops/connecting)。

Wi-Fi request 在 Android 13+／相應 targetSdk 使用 `NEARBY_WIFI_DEVICES` 執行期權限，範例宣告 neverForLocation。舊版本需處理定位權限及系統定位設定。Manifest 不等於已取得授權，Activity 需實作請求、拒絕與恢復路徑。參考 [附近 Wi-Fi 裝置權限](https://developer.android.com/develop/connectivity/wifi/wifi-permissions)。

完整 App 的 Manifest 以 targetSdk 33～36 為基準。依目前官方文件，**targetSdk 37 以上**直接連區域網路還需宣告及取得 `android.permission.ACCESS_LOCAL_NETWORK`；targetSdk ≤36 不要加入／請求此新權限。請依目標 SDK 遵循 [Local network permission](https://developer.android.com/privacy-and-security/local-network-permission)。

韌體使用 HTTP；network security config 只為 `192.168.4.1` 允許 cleartext，其他目的地仍禁止。將 XML 放入 res/xml 並在 application 指定 `android:networkSecurityConfig`，參考 [Network security configuration](https://developer.android.com/privacy-and-security/security-config)。

## App 驗收

- 行動網路同時開啟時，仍經指定 Wi-Fi Network 控制。
- 拒絕／撤回必要權限時有恢復路徑。
- 0～7 色塊與實體位置對上；必要時 App 顯示位置標示，不改 API 編號。
- App 離線後呼吸持續；關燈再開燈從最暗端開始。
- none 預覽未保存，now 成功後斷電恢復配色與效果。
- 400 不顯示成功；503 顯示「已套用、尚未保存」。
- 舊網頁操作切回整圈恆亮後，App 能讀回實際狀態。
