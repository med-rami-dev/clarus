package dev.medrami.clarusmic

import android.content.Context
import android.net.wifi.WifiManager
import android.os.Handler
import android.os.Looper
import org.json.JSONObject
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException

/**
 * Finds PCs running Clarus on the same Wi-Fi: a small broadcast on port 47810,
 * and every Clarus with "Let my phone connect" on answers with its name.
 */
class Discovery(context: Context, private val listener: (Map<String, Pc>) -> Unit) {

    class Pc(val name: String, val address: String, val port: Int)

    private val context = context.applicationContext
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var running = false
    private var thread: Thread? = null

    fun start() {
        if (running) return
        running = true
        thread = Thread({ loop() }, "clarus-discovery").also { it.start() }
    }

    fun stop() {
        running = false
        thread?.interrupt()
        thread = null
    }

    private fun loop() {
        val lastSeen = LinkedHashMap<String, Pc>()
        val seenAt = LinkedHashMap<String, Long>()
        val ask = """{"clarus":"discover","v":1}""".toByteArray()
        while (running) {
            try {
                DatagramSocket().use { socket ->
                    socket.broadcast = true
                    socket.soTimeout = 300
                    for (target in targets()) socket.send(DatagramPacket(ask, ask.size, target, PORT))

                    val until = System.currentTimeMillis() + 1500
                    val buf = ByteArray(512)
                    while (running && System.currentTimeMillis() < until) {
                        val packet = DatagramPacket(buf, buf.size)
                        try {
                            socket.receive(packet)
                        } catch (e: SocketTimeoutException) {
                            continue
                        }
                        try {
                            val o = JSONObject(String(packet.data, 0, packet.length))
                            if (o.optString("clarus") != "here") continue
                            val address = packet.address.hostAddress ?: continue
                            lastSeen[address] = Pc(o.optString("name", address), address, o.optInt("port", MicService.PORT))
                            seenAt[address] = System.currentTimeMillis()
                        } catch (ignored: Exception) {
                            // not from Clarus
                        }
                    }
                }
            } catch (e: Exception) {
                // No network right now: try again in a moment
            }

            // Forget PCs that stopped answering
            val now = System.currentTimeMillis()
            seenAt.entries.removeAll { (address, at) -> (now - at > 7000).also { if (it) lastSeen.remove(address) } }
            val copy = LinkedHashMap(lastSeen)
            main.post { if (running) listener(copy) }

            try {
                Thread.sleep(2000)
            } catch (e: InterruptedException) {
                return
            }
        }
    }

    private fun targets(): List<InetAddress> {
        val all = InetAddress.getByName("255.255.255.255")
        try {
            val wifi = context.getSystemService(Context.WIFI_SERVICE) as WifiManager?
            @Suppress("DEPRECATION") val dhcp = wifi?.dhcpInfo
            if (dhcp != null && dhcp.ipAddress != 0 && dhcp.netmask != 0) {
                val b = (dhcp.ipAddress and dhcp.netmask) or dhcp.netmask.inv()
                val subnet = byteArrayOf(b.toByte(), (b shr 8).toByte(), (b shr 16).toByte(), (b shr 24).toByte())
                return listOf(all, InetAddress.getByAddress(subnet))
            }
        } catch (ignored: Exception) {
            // fall back to the general broadcast
        }
        return listOf(all)
    }

    companion object {
        const val PORT = 47810
    }
}
