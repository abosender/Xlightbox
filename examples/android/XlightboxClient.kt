package com.example.xlightbox

import android.net.Network
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject

enum class SavePolicy(val wireValue: String) { AUTO("auto"), NOW("now"), NONE("none") }

class XlightboxHttpException(val status: Int, val response: JSONObject) :
    IOException("Xlightbox HTTP $status: ${response.optJSONObject("error")?.optString("message")}")

/** Integration example: supply the Network from WifiNetworkSpecifier.onAvailable().
 * This pins each request to the device Wi-Fi even if mobile data remains the default.
 * UI should conflate slider changes; this client serializes requests, not UI events.
 */
class XlightboxClient(private val network: Network) {
    private val mutex = Mutex()

    suspend fun info(): JSONObject = request("GET", "/api/v1/info")
    suspend fun state(): JSONObject = request("GET", "/api/v1/state")
    suspend fun update(fields: JSONObject): JSONObject = request("POST", "/api/v1/state", fields)
    suspend fun save(): JSONObject = request("POST", "/api/v1/save", JSONObject())

    suspend fun setSolid(color: String, brightness: Int = 40,
                         save: SavePolicy = SavePolicy.AUTO): JSONObject = update(
        JSONObject().put("color", color).put("brightness", brightness).put("on", true)
            .put("effect", JSONObject().put("type", "static")).put("save", save.wireValue)
    )

    /** Changes only supplied indices; keeps the current effect, brightness and on/off. */
    suspend fun setPixels(colors: Map<Int, String>, save: SavePolicy = SavePolicy.AUTO): JSONObject {
        require(colors.isNotEmpty() && colors.keys.all { it in 0..7 })
        val pixels = JSONArray()
        colors.toSortedMap().forEach { (index, color) ->
            pixels.put(JSONObject().put("index", index).put("color", color))
        }
        return update(JSONObject().put("pixels", pixels).put("save", save.wireValue))
    }

    /** Keeps each LED's color. Period is one complete dim-bright-dim cycle. */
    suspend fun breathe(periodMs: Int = 4000, minPercent: Int = 10, maxPercent: Int = 100,
                        brightness: Int = 60, save: SavePolicy = SavePolicy.NOW): JSONObject = update(
        JSONObject().put("on", true).put("brightness", brightness).put("save", save.wireValue)
            .put("effect", JSONObject().put("type", "breathe").put("periodMs", periodMs)
                .put("minPercent", minPercent).put("maxPercent", maxPercent))
    )

    suspend fun stopBreathing(save: SavePolicy = SavePolicy.NOW): JSONObject = update(
        JSONObject().put("effect", JSONObject().put("type", "static")).put("save", save.wireValue)
    )

    suspend fun power(on: Boolean, save: SavePolicy = SavePolicy.NOW): JSONObject = update(
        JSONObject().put("on", on).put("save", save.wireValue)
    )

    private suspend fun request(method: String, path: String, body: JSONObject? = null): JSONObject =
        mutex.withLock {
            withContext(Dispatchers.IO) {
                val connection = network.openConnection(URL("http://192.168.4.1$path")) as HttpURLConnection
                try {
                    connection.requestMethod = method
                    connection.connectTimeout = 3000
                    connection.readTimeout = 5000
                    connection.instanceFollowRedirects = false
                    connection.useCaches = false
                    connection.setRequestProperty("Accept", "application/json")
                    if (body != null) {
                        val bytes = body.toString().toByteArray(Charsets.UTF_8)
                        require(bytes.size <= 2048) { "Request body exceeds 2048 bytes" }
                        connection.doOutput = true
                        connection.setRequestProperty("Content-Type", "application/json; charset=utf-8")
                        connection.setFixedLengthStreamingMode(bytes.size)
                        connection.outputStream.use { it.write(bytes) }
                    }
                    val status = connection.responseCode
                    val stream = if (status >= 400) connection.errorStream else connection.inputStream
                    val text = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() }
                        ?: throw IOException("Empty response (HTTP $status)")
                    val json = try { JSONObject(text) } catch (error: Exception) {
                        throw IOException("Non-JSON response (HTTP $status); check Xlightbox Wi-Fi", error)
                    }
                    if (status != 200) throw XlightboxHttpException(status, json)
                    json
                } finally {
                    connection.disconnect()
                }
            }
        }
}
