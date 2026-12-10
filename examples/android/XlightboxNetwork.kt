package com.example.xlightbox

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.wifi.WifiNetworkSpecifier
import android.os.Build
import androidx.annotation.RequiresApi

/** Call connect/close on the UI thread after obtaining runtime permissions.
 * Callbacks run on Android's connectivity thread; dispatch UI work to the main thread.
 */
@RequiresApi(Build.VERSION_CODES.Q)
class XlightboxNetwork(context: Context) : AutoCloseable {
    private val connectivity = context.applicationContext.getSystemService(ConnectivityManager::class.java)
    private var callback: ConnectivityManager.NetworkCallback? = null

    fun connect(password: String, onConnected: (Network) -> Unit,
                onLost: (Network) -> Unit, onUnavailable: () -> Unit) {
        require(password.length in 8..63)
        close()
        val specifier = WifiNetworkSpecifier.Builder()
            .setSsid("Xlightbox").setWpa2Passphrase(password).build()
        val request = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .setNetworkSpecifier(specifier).build()
        val lostHandler = onLost
        val unavailableHandler = onUnavailable
        val listener = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) { onConnected(network) }
            override fun onLost(network: Network) { lostHandler(network) }
            override fun onUnavailable() { unavailableHandler() }
        }
        callback = listener
        try {
            connectivity.requestNetwork(request, listener)
        } catch (error: RuntimeException) {
            callback = null
            throw error
        }
    }

    override fun close() {
        callback?.let {
            try { connectivity.unregisterNetworkCallback(it) } catch (_: IllegalArgumentException) { }
        }
        callback = null
    }
}
