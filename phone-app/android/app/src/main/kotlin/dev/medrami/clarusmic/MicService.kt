package dev.medrami.clarusmic

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.MediaRecorder
import android.media.MicrophoneDirection
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.provider.Settings
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.io.InputStream
import java.net.InetSocketAddress
import java.net.Socket
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Records the phone's mic and sends it to Clarus on the PC, in the background,
 * with a notification while it runs.
 *
 * Protocol (same as the Clarus engine's PhoneMic.h):
 *   phone -> PC  {"clarus":1,"name":"Pixel 7","code":"4821","rate":48000,"formats":["f32","s16"]}\n
 *   PC -> phone  {"ok":true,"pc":"DESKTOP-1","format":"f32"}\n   or {"ok":false,"reason":"code"}\n
 *   phone -> PC  mono samples at 48 kHz, 10 ms at a time, until stopped: 32-bit
 *                little-endian floats when the reply says "format":"f32", otherwise
 *                16-bit little-endian integers (Clarus 1.5.20 and older).
 * Over USB the phone connects to 127.0.0.1, which "adb reverse" (run by Clarus)
 * carries to the PC, so no code is needed there.
 */
class MicService : Service() {

    /** What the screen shows. */
    enum class Phase { IDLE, CONNECTING, LIVE, RETRYING, WRONG_CODE, REFUSED, MIC_BUSY }

    class Status(
        @JvmField val phase: Phase,
        @JvmField val usb: Boolean,
        @JvmField val muted: Boolean,
        @JvmField val pc: String,
        @JvmField val host: String,
    ) {
        fun running() = phase == Phase.CONNECTING || phase == Phase.LIVE || phase == Phase.RETRYING
    }

    interface Listener {
        fun onStatus(status: Status)
        fun onLevel(peak: Float)
    }

    @Volatile private var running = false
    @Volatile private var muted = false
    @Volatile private var socket: Socket? = null
    private var worker: Thread? = null
    private var host = ""
    private var code = ""
    private var pcName = ""
    private var usb = false
    private var phoneClean = false
    private var wakeLock: PowerManager.WakeLock? = null
    private var wifiLock: WifiManager.WifiLock? = null
    private var wifiPowerLock: WifiManager.WifiLock? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> stopAll(Phase.IDLE)
            ACTION_MUTE -> {
                muted = !muted
                publish(status.phase)
            }
            ACTION_START -> if (!running) {
                usb = intent.getBooleanExtra(EXTRA_USB, false)
                host = if (usb) "127.0.0.1" else intent.getStringExtra(EXTRA_HOST).orEmpty()
                code = intent.getStringExtra(EXTRA_CODE).orEmpty()
                phoneClean = intent.getBooleanExtra(EXTRA_PHONE_CLEAN, false)
                muted = false
                pcName = ""
                begin()
            }
        }
        return START_NOT_STICKY
    }

    private fun begin() {
        running = true
        publish(Phase.CONNECTING)
        val n = notification()
        if (Build.VERSION.SDK_INT >= 29) startForeground(NOTIFICATION, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE)
        else startForeground(NOTIFICATION, n)

        val power = getSystemService(Context.POWER_SERVICE) as PowerManager
        wakeLock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "ClarusMic:mic").apply { acquire(12 * 60 * 60 * 1000L) }
        if (!usb) {
            val wifi = applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager
            // Low latency mode only works while the screen is on, so also keep Wi-Fi out of
            // power saving with the older high performance lock, which covers a locked phone
            // on Android 10 to 13 (later versions ignore it).
            @Suppress("DEPRECATION")
            wifiPowerLock = wifi.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "ClarusMic:wifi-power").apply { acquire() }
            if (Build.VERSION.SDK_INT >= 29)
                wifiLock = wifi.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "ClarusMic:wifi").apply { acquire() }
        }

        worker = Thread({ loop() }, "clarus-mic").apply {
            priority = Thread.MAX_PRIORITY
            start()
        }
    }

    private fun loop() {
        var firstTry = true
        while (running) {
            publish(if (firstTry) Phase.CONNECTING else Phase.RETRYING)
            firstTry = false
            val end = stream()
            if (!running) return               // stopped from the screen or the notification
            if (end != null) {                 // Clarus said no, or the mic is not available: stop
                main.post { stopAll(end) }
                return
            }
            pause(if (usb) 1500 else 1000)
        }
    }

    /** One connection. Returns null to try again, or the phase to stop with. */
    private fun stream(): Phase? {
        val s = Socket()
        socket = s
        var mic: Mic? = null
        try {
            s.tcpNoDelay = true
            s.sendBufferSize = 64 * 1024     // about a third of a second of sound; keeps the delay short when Wi-Fi stalls
            try { s.trafficClass = 0xB8 } catch (ignored: Exception) { }   // "voice": routers that honour it send it first
            s.connect(InetSocketAddress(host, PORT), 3000)
            s.soTimeout = 5000
            val out = s.getOutputStream()
            val input = s.getInputStream()

            val hello = JSONObject()
                .put("clarus", 1)
                .put("name", deviceName())
                .put("code", code)
                .put("rate", RATE)
                .put("formats", JSONArray().put("f32").put("s16"))
            out.write("$hello\n".toByteArray())
            out.flush()

            val reply = JSONObject(readLine(input))
            if (!reply.optBoolean("ok")) {
                return if (reply.optString("reason") == "code") Phase.WRONG_CODE else Phase.REFUSED
            }
            pcName = reply.optString("pc", "")
            val sendFloats = reply.optString("format") == "f32"   // older Clarus: 16-bit
            s.soTimeout = 0

            mic = openMic() ?: return Phase.MIC_BUSY
            val recorder = mic.recorder
            recorder.startRecording()
            if (recorder.recordingState != AudioRecord.RECORDSTATE_RECORDING) return Phase.MIC_BUSY
            publish(Phase.LIVE)

            val samples = FloatArray(FRAME)
            val shorts = ShortArray(FRAME)
            val bytes = ByteArray(FRAME * 4)
            var lastLevel = 0L
            var peak = 0f
            while (running) {
                val got = if (mic.floats) {
                    recorder.read(samples, 0, FRAME, AudioRecord.READ_BLOCKING)
                } else {
                    val n = recorder.read(shorts, 0, FRAME)
                    for (i in 0 until n) samples[i] = shorts[i] / 32768f
                    n
                }
                if (got <= 0) return if (running) Phase.MIC_BUSY else null
                val silent = muted
                var b = 0
                for (i in 0 until got) {
                    val x = if (silent) 0f else samples[i]
                    if (sendFloats) {
                        val bits = java.lang.Float.floatToRawIntBits(x)
                        bytes[b] = bits.toByte()
                        bytes[b + 1] = (bits shr 8).toByte()
                        bytes[b + 2] = (bits shr 16).toByte()
                        bytes[b + 3] = (bits shr 24).toByte()
                        b += 4
                    } else {
                        val v = (x * 32768f).roundToInt().coerceIn(-32768, 32767)
                        bytes[b] = v.toByte()
                        bytes[b + 1] = (v shr 8).toByte()
                        b += 2
                    }
                    val a = abs(samples[i])
                    if (a > peak) peak = a
                }
                out.write(bytes, 0, b)

                val now = System.currentTimeMillis()
                if (now - lastLevel > 50) {
                    val shown = if (silent) 0f else peak
                    listener?.let { l -> main.post { l.onLevel(shown) } }
                    peak = 0f
                    lastLevel = now
                }
            }
            return null
        } catch (e: Exception) {
            return null       // Clarus not listening yet, Wi-Fi dropped, cable pulled: keep trying
        } finally {
            mic?.recorder?.let {
                try { it.stop() } catch (ignored: Exception) { }
                it.release()
            }
            try { s.close() } catch (ignored: IOException) { }
            socket = null
        }
    }

    /** The phone's mic, recording either 32-bit floats or 16-bit samples. */
    private class Mic(val recorder: AudioRecord, val floats: Boolean)

    private fun openMic(): Mic? {
        var source = if (phoneClean) {
            MediaRecorder.AudioSource.VOICE_COMMUNICATION   // the phone's own noise and echo reduction
        } else {
            MediaRecorder.AudioSource.VOICE_RECOGNITION     // plain, without call processing
        }
        if (!phoneClean && Build.VERSION.SDK_INT >= 24) {
            // Unprocessed: no gain control, no noise reduction, and a flat sound up to
            // at least 7 kHz, which is the cleanest a phone offers
            val am = getSystemService(Context.AUDIO_SERVICE) as AudioManager
            if (am.getProperty(AudioManager.PROPERTY_SUPPORT_AUDIO_SOURCE_UNPROCESSED) == "true")
                source = MediaRecorder.AudioSource.UNPROCESSED
        }
        // 32-bit float first: no rounding, and phones that record at more than 16 bits keep
        // it. Then 16-bit, which every phone has.
        for (encoding in intArrayOf(AudioFormat.ENCODING_PCM_FLOAT, AudioFormat.ENCODING_PCM_16BIT)) {
            val bytesPerSample = if (encoding == AudioFormat.ENCODING_PCM_FLOAT) 4 else 2
            val min = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, encoding)
            if (min <= 0) continue
            try {
                // A whole second of room: if Wi-Fi stalls, the mic keeps recording into it
                // instead of losing sound, and it all goes out when Wi-Fi is back.
                val r = AudioRecord(source, RATE, AudioFormat.CHANNEL_IN_MONO, encoding, maxOf(min, RATE * bytesPerSample))
                if (r.state != AudioRecord.STATE_INITIALIZED) { r.release(); continue }
                if (Build.VERSION.SDK_INT >= 29) r.setPreferredMicrophoneDirection(MicrophoneDirection.MIC_DIRECTION_TOWARDS_USER)
                return Mic(r, encoding == AudioFormat.ENCODING_PCM_FLOAT)
            } catch (e: Exception) {
                continue
            }
        }
        return null
    }

    private fun deviceName(): String {
        var name: String? = if (Build.VERSION.SDK_INT >= 25)
            Settings.Global.getString(contentResolver, Settings.Global.DEVICE_NAME) else null
        if (name.isNullOrBlank()) {
            val maker = Build.MANUFACTURER.orEmpty()
            val model = Build.MODEL ?: "Phone"
            name = when {
                model.lowercase().startsWith(maker.lowercase()) -> model
                maker.isEmpty() -> model
                else -> maker.replaceFirstChar { it.uppercaseChar() } + " " + model
            }
        }
        return name.take(60)
    }

    private fun stopAll(phase: Phase) {
        running = false
        try { socket?.close() } catch (ignored: IOException) { }
        worker?.interrupt()
        worker = null
        wakeLock?.let { if (it.isHeld) it.release() }
        wifiLock?.let { if (it.isHeld) it.release() }
        wifiPowerLock?.let { if (it.isHeld) it.release() }
        wakeLock = null
        wifiLock = null
        wifiPowerLock = null
        muted = false
        publish(phase)
        if (Build.VERSION.SDK_INT >= 24) stopForeground(STOP_FOREGROUND_REMOVE)
        else @Suppress("DEPRECATION") stopForeground(true)
        stopSelf()
    }

    override fun onDestroy() {
        if (running) stopAll(Phase.IDLE)
        super.onDestroy()
    }

    private fun publish(phase: Phase) {
        status = Status(phase, usb, muted, pcName, host)
        main.post {
            listener?.onStatus(status)
            if (running) {
                val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
                nm.notify(NOTIFICATION, notification())
            }
        }
    }

    private fun notification(): Notification {
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        val b = if (Build.VERSION.SDK_INT >= 26) {
            if (nm.getNotificationChannel(CHANNEL) == null) {
                nm.createNotificationChannel(NotificationChannel(CHANNEL, "Phone mic", NotificationManager.IMPORTANCE_LOW).apply {
                    description = "Shows while your phone is the mic of your PC"
                    setShowBadge(false)
                })
            }
            Notification.Builder(this, CHANNEL)
        } else {
            @Suppress("DEPRECATION") Notification.Builder(this)
        }

        val flags = PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), flags)
        val stop = PendingIntent.getService(this, 1, Intent(this, MicService::class.java).setAction(ACTION_STOP), flags)
        val mute = PendingIntent.getService(this, 2, Intent(this, MicService::class.java).setAction(ACTION_MUTE), flags)

        val st = status
        val where = st.pc.ifEmpty { "your PC" }
        val (title, text) = when (st.phase) {
            Phase.LIVE -> (if (st.muted) "Muted" else "Your phone is the mic") to
                (if (st.usb) "By USB to $where" else "Over Wi-Fi to $where")
            Phase.RETRYING -> "Connecting again…" to
                (if (st.usb) "Check the cable and that Clarus is open" else "Check the Wi-Fi and that Clarus is open")
            else -> "Connecting…" to
                (if (st.usb) "Looking for Clarus over USB" else "Looking for Clarus at ${st.host}")
        }

        b.setSmallIcon(R.drawable.ic_mic)
            .setContentTitle(title)
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .setColor(getColor(R.color.accent))
            .setCategory(Notification.CATEGORY_SERVICE)
            .addAction(Notification.Action.Builder(null, if (st.muted) "Unmute" else "Mute", mute).build())
            .addAction(Notification.Action.Builder(null, "Stop", stop).build())
        if (Build.VERSION.SDK_INT >= 31) b.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE)
        return b.build()
    }

    companion object {
        const val PORT = 47811
        const val RATE = 48000
        private const val FRAME = RATE / 100          // 10 ms

        const val ACTION_START = "dev.medrami.clarusmic.START"
        const val ACTION_STOP = "dev.medrami.clarusmic.STOP"
        const val ACTION_MUTE = "dev.medrami.clarusmic.MUTE"
        const val EXTRA_HOST = "host"
        const val EXTRA_CODE = "code"
        const val EXTRA_USB = "usb"
        const val EXTRA_PHONE_CLEAN = "phoneClean"

        private const val CHANNEL = "mic"
        private const val NOTIFICATION = 1

        @Volatile private var listener: Listener? = null
        @Volatile private var status = Status(Phase.IDLE, false, false, "", "")
        private val main = Handler(Looper.getMainLooper())

        @JvmStatic
        fun setListener(l: Listener?) {
            listener = l
            l?.onStatus(status)
        }

        @JvmStatic
        fun status(): Status = status

        private fun readLine(input: InputStream): String {
            val line = StringBuilder()
            while (line.length < 2048) {
                val c = input.read()
                if (c < 0) throw IOException("closed")
                if (c == '\n'.code) break
                line.append(c.toChar())
            }
            return line.toString()
        }

        private fun pause(ms: Long) {
            try { Thread.sleep(ms) } catch (ignored: InterruptedException) { }
        }
    }
}
