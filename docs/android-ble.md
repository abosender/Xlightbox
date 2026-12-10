# Android BLE 整合

保留 [Wi-Fi client](android.md)，新增 [XlightboxBleClient.kt](../examples/android/XlightboxBleClient.kt) 與 [XlightboxBleProtocol.kt](../examples/android/XlightboxBleProtocol.kt)。兩者都有 `info()`、`state()`、`update(JSONObject)`、`save()`，App 可選擇傳輸方式。BLE 不需連 Xlightbox Wi-Fi，也不需 HTTP cleartext 設定。

BLE 範例最低 API 23、compileSdk 33 以上，需要專案既有的 kotlinx-coroutines-android；JSONObject 與 Bluetooth API 由 Android 提供。本環境沒有 Android SDK／Java，範例尚未編譯或真機驗證；不是完整 APK、掃描選擇畫面或權限 Activity。

## 權限與掃描

合併 [Manifest 片段](../examples/android/AndroidManifest.fragment.xml)。Android 12+ 執行期取得 BLUETOOTH_SCAN、BLUETOOTH_CONNECT；舊版 BLE 掃描需定位權限／定位服務。片段的定位 maxSdk 32 是因 Wi-Fi 仍有需求，不代表 Android 12+ BLE 需要定位。App 不作 peripheral 廣播，不需 BLUETOOTH_ADVERTISE。

處理缺少硬體、藍牙關閉、拒絕權限及系統開啟藍牙提示；`@SuppressLint("MissingPermission")` 不代表已授權。參考 [Android Bluetooth permissions](https://developer.android.com/develop/connectivity/bluetooth/bt-permissions)。

取得權限並啟用 BluetoothAdapter 後，以 service UUID 掃描並讓使用者選擇，不自動連第一個同名裝置：

```kotlin
val scanner = bluetoothAdapter.bluetoothLeScanner
val callback = object : ScanCallback() {
    override fun onScanResult(callbackType: Int, result: ScanResult) {
        // Add/update result.device in UI; deduplicate by address during this scan.
    }
    override fun onScanFailed(errorCode: Int) { /* Show error; allow retry. */ }
}
val filter = ScanFilter.Builder()
    .setServiceUuid(ParcelUuid(XlightboxBleProtocol.SERVICE)).build()
scanner.startScan(listOf(filter), ScanSettings.Builder().build(), callback)
// In a timer (~10 seconds), on selection, or on leaving the screen:
// scanner.stopScan(callback)
```

需要 android.bluetooth.le.*、android.os.ParcelUuid imports，App 負責掃描停止與 UI 生命週期。

首次 GATT 連線接受系統配對提示；client 等待 bond、探索服務、協商 MTU、寫 indication CCCD。裝置無配對碼核對／按鍵開放限制。重連使用同一 bond；清除任一端金鑰後若配對失敗，在系統忘記舊裝置再重配。

## 控制

```kotlin
// Lifecycle-owned coroutine; keep the client for the control session.
val client = XlightboxBleClient.connect(applicationContext, selectedDevice)
try {
    val info = client.info()
    check(info.getInt("apiVersion") == 1)
    val current = client.state()
    // Render current; check deviceId when multiple Xlightboxes are nearby.
    val next = client.update(JSONObject("""
      {
        "on":true,"brightness":60,
        "pixels":[{"index":0,"color":"#FF0000"},{"index":3,"color":"#00FF00"},{"index":7,"color":"#0000FF"}],
        "effect":{"type":"breathe","periodMs":4000,"minPercent":10,"maxPercent":100},
        "save":"now"
      }
    """.trimIndent()))
    // Render next.saved/storageOk.
} catch (error: XlightboxBleException) {
    // 400: invalid parameters; 503: applied, but not saved. Render response.
} finally {
    client.close() // Persistent screen: close when the control session ends instead.
}
```

另處理 IOException、權限撤回、connect 失敗及 coroutine 取消；取消例外應繼續傳遞。connect 失敗自行 close；配對取消不能顯示連線成功。

update 欄位同 Wi-Fi，envelope／分段由 client 產生。停止呼吸傳 `{"effect":{"type":"static"},"save":"now"}`；單顆預覽傳 `{"pixels":[{"index":2,"color":"#55AAFF"}],"save":"none"}`；完成後 save()。

## 非同步規則

- Mutex 保證完整請求單飛；每次 GATT write 等 callback，回應收齊 END 才完成。Android 13+ 用 byte array write API，舊版使用相容呼叫，見 [BluetoothGatt](https://developer.android.com/reference/android/bluetooth/BluetoothGatt)。
- indication 可能早於最後一個 write callback；範例分開接收操作事件與回應資料。
- 滑桿合併最新值：上一請求完成後再送目前最新值，拖動 none、放開 now，不能把每個事件都排隊。MTU 23 較慢。
- Wi-Fi client 仍用指定 Network.openConnection，BLE 不需 Wi-Fi 路由。同一 App 建議選一種送控制，另一種備援；切換時讀回 state。
- 閒置每 1～2 秒 get，拖曳或有在途請求時略過。不要把舊 GET 回應覆蓋較新的使用者操作。
- 通訊逾時／取消／解碼失敗會關閉 session。重連後先 get，不自動重播可能過時的 mutation。
- revision 僅在設定改變時增加；saved 可因自動保存獨立改變，不能只比較 revision。

完整 UUID、封包、限制與安全說明見 [BLE API](ble-api.md)。
