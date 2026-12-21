package expo.modules.brewpilotlan

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.Base64
import expo.modules.kotlin.Promise
import expo.modules.kotlin.modules.Module
import expo.modules.kotlin.modules.ModuleDefinition
import java.net.Inet4Address
import java.net.InetAddress
import java.net.Proxy
import java.net.Socket
import java.net.URL
import java.security.MessageDigest
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory
import javax.net.ssl.X509TrustManager

private class PinnedServer(private val pin: ByteArray) : X509TrustManager {
  override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()

  override fun checkClientTrusted(chain: Array<out X509Certificate>, authType: String) {
    throw CertificateException("Client certificates are not supported")
  }

  override fun checkServerTrusted(chain: Array<out X509Certificate>, authType: String) {
    if (!matches(chain.firstOrNull())) throw CertificateException("Machine certificate changed")
  }

  fun matches(leaf: X509Certificate?): Boolean = leaf != null &&
    MessageDigest.isEqual(pin, MessageDigest.getInstance("SHA-256").digest(leaf.encoded))
}

// Some Android providers enable legacy protocols even with a versioned SSLContext.
private class ModernTlsSockets(private val delegate: SSLSocketFactory) : SSLSocketFactory() {
  private fun restrict(socket: Socket): SSLSocket = (socket as SSLSocket).apply {
    enabledProtocols = enabledProtocols.filter { it == "TLSv1.2" || it == "TLSv1.3" }.toTypedArray()
  }

  override fun getDefaultCipherSuites(): Array<String> = delegate.defaultCipherSuites
  override fun getSupportedCipherSuites(): Array<String> = delegate.supportedCipherSuites
  override fun createSocket(): Socket = restrict(delegate.createSocket())
  override fun createSocket(socket: Socket, host: String, port: Int, autoClose: Boolean): Socket =
    restrict(delegate.createSocket(socket, host, port, autoClose))
  override fun createSocket(host: String, port: Int): Socket = restrict(delegate.createSocket(host, port))
  override fun createSocket(host: String, port: Int, local: InetAddress, localPort: Int): Socket =
    restrict(delegate.createSocket(host, port, local, localPort))
  override fun createSocket(host: InetAddress, port: Int): Socket = restrict(delegate.createSocket(host, port))
  override fun createSocket(host: InetAddress, port: Int, local: InetAddress, localPort: Int): Socket =
    restrict(delegate.createSocket(host, port, local, localPort))
}

private fun readReply(connection: HttpsURLConnection, limit: Int): String = connection.inputStream.use { stream ->
  val buffer = ByteArray(limit + 1)
  var length = 0
  while (length < buffer.size) {
    val count = stream.read(buffer, length, buffer.size - length)
    if (count == -1) break
    length += count
  }
  check(length <= limit) { "LAN reply too large" }
  Base64.encodeToString(buffer, 0, length, Base64.NO_WRAP)
}

// The legacy resolver allows only one active resolution at a time. Keep the queue on the main thread.
@Suppress("DEPRECATION")
private class BonjourScan(private val manager: NsdManager, private val promise: Promise) : NsdManager.DiscoveryListener {
  private val main = Handler(Looper.getMainLooper())
  private val seen = mutableMapOf<String, NsdServiceInfo>()
  private val queue = ArrayDeque<NsdServiceInfo>()
  private val results = mutableMapOf<String, Map<String, String>>()
  private var resolving = false
  private var done = false

  fun start() {
    try {
      manager.discoverServices("_brewpilot._tcp.", NsdManager.PROTOCOL_DNS_SD, this)
      main.postDelayed({ finish() }, 3000)
    } catch (error: Exception) {
      promise.reject("LAN_DISCOVERY", "Local discovery is unavailable", error)
    }
  }

  override fun onDiscoveryStarted(type: String) = Unit
  override fun onDiscoveryStopped(type: String) = Unit
  override fun onStartDiscoveryFailed(type: String, error: Int) { main.post { finish() } }
  override fun onStopDiscoveryFailed(type: String, error: Int) = Unit

  override fun onServiceFound(service: NsdServiceInfo) {
    main.post {
      if (!done && seen.putIfAbsent(service.serviceName, service) == null) {
        queue.add(service)
        resolveNext()
      }
    }
  }

  override fun onServiceLost(service: NsdServiceInfo) {
    main.post {
      seen.remove(service.serviceName)
      results.remove(service.serviceName)
    }
  }

  private fun resolveNext() {
    if (done || resolving) return
    while (queue.isNotEmpty()) {
      val candidate = queue.removeFirst()
      if (seen[candidate.serviceName] !== candidate) continue
      resolving = true
      try {
        manager.resolveService(candidate, object : NsdManager.ResolveListener {
          override fun onResolveFailed(service: NsdServiceInfo, error: Int) { main.post { resolved(candidate, null) } }
          override fun onServiceResolved(service: NsdServiceInfo) { main.post { resolved(candidate, service) } }
        })
        return
      } catch (_: IllegalArgumentException) {
        resolving = false
      } catch (_: SecurityException) {
        finish()
        return
      }
    }
  }

  private fun resolved(candidate: NsdServiceInfo, resolved: NsdServiceInfo?) {
    if (done) return
    if (resolved?.port == 443 && seen[candidate.serviceName] === candidate) {
      val host = if (Build.VERSION.SDK_INT >= 34) resolved.hostAddresses.filterIsInstance<Inet4Address>().firstOrNull()
        else resolved.host as? Inet4Address
      val address = host?.hostAddress
      val identity = resolved.attributes["id"]?.toString(Charsets.UTF_8)
      if (address != null && identity != null) results[candidate.serviceName] = mapOf("identity" to identity, "address" to address)
    }
    resolving = false
    resolveNext()
  }

  private fun finish() {
    if (done) return
    done = true
    try {
      manager.stopServiceDiscovery(this)
    } catch (_: IllegalArgumentException) { /* Already stopped. */ }
    catch (_: SecurityException) { /* Permission disappeared during discovery. */ }
    promise.resolve(results.values.toList())
  }
}

class BrewPilotLanModule : Module() {
  override fun definition() = ModuleDefinition {
    Name("BrewPilotLan")

    Function("needsLocalNetworkPermission") {
      Build.VERSION.SDK_INT >= 37 && (appContext.reactContext?.applicationInfo?.targetSdkVersion ?: 0) >= 37
    }

    AsyncFunction("discover") { promise: Promise ->
      val context = appContext.reactContext ?: error("Local network unavailable")
      val manager = context.getSystemService(Context.NSD_SERVICE) as NsdManager
      Handler(Looper.getMainLooper()).post { BonjourScan(manager, promise).start() }
    }

    AsyncFunction("exchange") { host: String, route: String, pin: String, bearer: String, payload: String ->
      val install = route == "firmwareInstall"
      val check = route == "firmware/check"
      val read = route == "status" || route == "firmware"
      val digest = Base64.decode(pin, Base64.NO_WRAP)
      val body = Base64.decode(payload, Base64.NO_WRAP)
      require(digest.size == 32 && bearer.matches(Regex("[0-9a-f]{64}")) && body.size <= 172)
      require(host.matches(Regex("[a-zA-Z0-9.-]+")) && (read || install || check || route == "session" || route == "command"))
      require(!(read || check) || body.isEmpty())
      require(!install || (body.size == 32 && body.all { it in 48..57 || it in 97..102 }))
      val pinned = PinnedServer(digest)
      val tls = if (Build.VERSION.SDK_INT >= 29) SSLContext.getInstance("TLSv1.3") else SSLContext.getInstance("TLSv1.2")
      tls.init(null, arrayOf(pinned), null)
      val path = if (install) "/v3/firmware" else "/v3/$route"
      val connection = URL("https", host, 443, path).openConnection(Proxy.NO_PROXY) as HttpsURLConnection
      connection.sslSocketFactory = ModernTlsSockets(tls.socketFactory)
      // The exact enrolled certificate identifies the machine regardless of its current IP.
      connection.hostnameVerifier = javax.net.ssl.HostnameVerifier { _, session ->
        pinned.matches(session.peerCertificates.firstOrNull() as? X509Certificate)
      }
      connection.instanceFollowRedirects = false
      connection.useCaches = false
      connection.connectTimeout = 4000
      connection.readTimeout = 4000
      connection.requestMethod = if (read) "GET" else "POST"
      connection.setRequestProperty("Connection", "close")
      connection.setRequestProperty("Authorization", "Bearer $bearer")
      connection.setRequestProperty("Content-Type", if (install) "text/plain" else "application/octet-stream")
      if (route == "status") connection.setRequestProperty("X-BrewPilot-Status-Version", "2")
      try {
        if (!read) {
          connection.doOutput = true
          connection.setFixedLengthStreamingMode(body.size)
          connection.outputStream.use { it.write(body) }
        }
        val status = connection.responseCode
        val expectedStatus = if (install || check) 202 else 200
        val limit = when (route) {
          "firmwareInstall", "firmware/check" -> 0
          "firmware" -> 4096
          else -> 244
        }
        val responseBody = if (status == expectedStatus) readReply(connection, limit) else ""
        mapOf("status" to status, "body" to responseBody)
      } finally {
        connection.disconnect()
      }
    }
  }
}
