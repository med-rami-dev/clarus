package dev.medrami.clarusmic

import java.net.Inet4Address
import java.net.NetworkInterface
import java.net.URLDecoder

/**
 * What the QR code on the Phone mic page of Clarus holds:
 *   clarusmic://connect?host=192.168.1.20,10.0.0.5&code=4821&name=DESKTOP-1
 * Every address of the PC, its 4-digit code and its name. The port is 47811
 * unless the link says otherwise. The same link opens the app from the camera.
 */
class PairLink(val hosts: List<String>, val code: String, val name: String, val port: Int) {

    /** The PC address on the same network as the phone, or the first one. */
    fun bestHost(phone: List<Pair<Long, Long>> = phoneNetworks()): String {
        for (host in hosts) {
            val h = number(host) ?: continue
            if (phone.any { (address, mask) -> mask != 0L && (address and mask) == (h and mask) }) return host
        }
        return hosts[0]
    }

    companion object {
        const val PORT = 47811

        fun parse(text: String?): PairLink? {
            val t = text?.trim() ?: return null
            val colon = t.indexOf(':')
            if (colon <= 0 || !t.substring(0, colon).equals("clarusmic", ignoreCase = true)) return null
            val q = t.indexOf('?')
            if (q < 0) return null
            val fields = HashMap<String, String>()
            for (pair in t.substring(q + 1).substringBefore('#').split('&')) {
                if (pair.isEmpty()) continue
                val eq = pair.indexOf('=')
                val key = decode(if (eq < 0) pair else pair.substring(0, eq)) ?: return null
                val value = decode(if (eq < 0) "" else pair.substring(eq + 1)) ?: return null
                fields[key] = value
            }
            val hosts = fields["host"].orEmpty().split(',').map { it.trim() }.filter { number(it) != null }
            val code = fields["code"].orEmpty().trim()
            if (hosts.isEmpty() || code.length != 4 || !code.all { it in '0'..'9' }) return null
            val port = fields["port"]?.toIntOrNull()?.takeIf { it in 1..65535 } ?: PORT
            return PairLink(hosts, code, fields["name"].orEmpty().take(60), port)
        }

        private fun decode(s: String): String? = try {
            URLDecoder.decode(s, "UTF-8")
        } catch (e: Exception) {
            null
        }

        /** "192.168.1.20" as a number, most significant byte first. */
        fun number(s: String): Long? {
            val parts = s.split('.')
            if (parts.size != 4) return null
            var n = 0L
            for (p in parts) {
                if (p.isEmpty() || p.length > 3 || !p.all { it in '0'..'9' }) return null
                val v = p.toInt()
                if (v > 255) return null
                n = (n shl 8) or v.toLong()
            }
            return n
        }

        /** The phone's own IPv4 networks, as (address, mask). */
        fun phoneNetworks(): List<Pair<Long, Long>> {
            val out = ArrayList<Pair<Long, Long>>()
            try {
                val all = NetworkInterface.getNetworkInterfaces() ?: return out
                for (nif in all) {
                    if (!nif.isUp || nif.isLoopback) continue
                    for (ia in nif.interfaceAddresses) {
                        val a = ia.address as? Inet4Address ?: continue
                        val bits = ia.networkPrefixLength.toInt()
                        if (bits !in 1..32) continue
                        val b = a.address
                        val address = ((b[0].toLong() and 0xFF) shl 24) or ((b[1].toLong() and 0xFF) shl 16) or
                            ((b[2].toLong() and 0xFF) shl 8) or (b[3].toLong() and 0xFF)
                        val mask = (0xFFFFFFFFL shl (32 - bits)) and 0xFFFFFFFFL
                        out.add(address to mask)
                    }
                }
            } catch (ignored: Exception) {
            }
            return out
        }
    }
}
