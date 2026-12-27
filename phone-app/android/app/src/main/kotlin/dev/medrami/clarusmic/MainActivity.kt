package dev.medrami.clarusmic

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.SharedPreferences
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.text.Editable
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast

class MainActivity : Activity(), MicService.Listener {

    private lateinit var prefs: SharedPreferences
    private lateinit var mic: MicButton
    private lateinit var title: TextView
    private lateinit var detail: TextView
    private lateinit var mute: TextView
    private lateinit var searchNote: TextView
    private lateinit var hostField: EditText
    private lateinit var codeField: EditText
    private lateinit var pcList: LinearLayout
    private lateinit var wifiPanel: View
    private lateinit var usbPanel: View
    private lateinit var phoneClean: Switch
    private lateinit var discovery: Discovery
    private var usb = false
    private var found: Map<String, Discovery.Pc> = emptyMap()
    private var last: MicService.Status? = null
    private var resumed = false

    private val dp get() = resources.displayMetrics.density
    private val host get() = hostField.text.toString().trim()
    private val code get() = codeField.text.toString().trim()

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        setContentView(R.layout.activity_main)
        EdgeToEdge.fit(this)
        EdgeToEdge.limitWidth(findViewById(R.id.page), 560)
        prefs = getSharedPreferences("clarus", MODE_PRIVATE)

        mic = findViewById(R.id.mic)
        title = findViewById(R.id.status_title)
        detail = findViewById(R.id.status_detail)
        mute = findViewById(R.id.mute)
        searchNote = findViewById(R.id.search_note)
        hostField = findViewById(R.id.host)
        codeField = findViewById(R.id.code)
        pcList = findViewById(R.id.pc_list)
        wifiPanel = findViewById(R.id.wifi_panel)
        usbPanel = findViewById(R.id.usb_panel)
        phoneClean = findViewById(R.id.phone_clean)

        usb = prefs.getBoolean("usb", false)
        val savedHost = prefs.getString("host", "").orEmpty()
        hostField.setText(savedHost)
        codeField.setText(prefs.getString("code_$savedHost", ""))
        phoneClean.isChecked = prefs.getBoolean("phoneClean", false)

        discovery = Discovery(this) { pcs -> found = pcs; showPcs() }

        mic.setOnClickListener { toggle() }
        mute.setOnClickListener { startService(Intent(this, MicService::class.java).setAction(MicService.ACTION_MUTE)) }
        findViewById<View>(R.id.mode_wifi).setOnClickListener { setMode(false) }
        findViewById<View>(R.id.mode_usb).setOnClickListener { setMode(true) }
        findViewById<View>(R.id.scan).setOnClickListener {
            startActivityForResult(Intent(this, ScanActivity::class.java), SCAN)
        }
        phoneClean.setOnCheckedChangeListener { _, on ->
            prefs.edit().putBoolean("phoneClean", on).apply()
            if (last?.running() == true) toast("Applies the next time you connect")
        }
        hostField.afterChange { text ->
            val h = text.trim()
            prefs.edit().putString("host", h).apply()
            // Each PC has its own code: bring back the one used with this PC
            val saved = prefs.getString("code_$h", null)
            if (saved != null && saved != codeField.text.toString()) codeField.setText(saved)
            showPcs()
        }
        codeField.afterChange { text -> prefs.edit().putString("code_$host", text.trim()).apply() }

        try {
            val version = packageManager.getPackageInfo(packageName, 0).versionName
            findViewById<TextView>(R.id.credit).text = "Crafted by Mohamed Rami  ·  $version"
        } catch (ignored: Exception) {
        }
        findViewById<View>(R.id.privacy).setOnClickListener { openLegal(LegalActivity.PRIVACY) }
        findViewById<View>(R.id.terms).setOnClickListener { openLegal(LegalActivity.TERMS) }

        setMode(usb)
        if (state == null) intent?.dataString?.let { usePairLink(it) }
    }

    private fun openLegal(which: String) =
        startActivity(Intent(this, LegalActivity::class.java).putExtra(LegalActivity.EXTRA_WHICH, which))

    // Opened from the camera app, or from a clarusmic:// link, while already running
    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        intent.dataString?.let { usePairLink(it) }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == SCAN && resultCode == RESULT_OK) data?.getStringExtra(ScanActivity.EXTRA_LINK)?.let { usePairLink(it) }
    }

    /** Fills in the PC and code from the QR code in Clarus, then connects. */
    private fun usePairLink(text: String) {
        val link = PairLink.parse(text)
        if (link == null) {
            toast("That QR code is not from Clarus")
            return
        }
        val pick = link.bestHost()
        val wasRunning = last?.running() == true || MicService.status().running()
        if (wasRunning && !usb && pick == host && link.code == code) return   // already connected to this PC
        if (wasRunning) startService(Intent(this, MicService::class.java).setAction(MicService.ACTION_STOP))
        last = null
        usb = true
        setMode(false)
        if (link.name.isNotEmpty()) prefs.edit().putString("name_$pick", link.name).apply()
        hostField.setText(pick)
        codeField.setText(link.code)
        hostField.clearFocus()
        codeField.clearFocus()
        // Give the old connection a moment to close before the new one starts
        if (wasRunning) mic.postDelayed({ toggle() }, 500) else toggle()
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        MicService.setListener(this)
        if (!usb) discovery.start()
    }

    override fun onPause() {
        super.onPause()
        resumed = false
        MicService.setListener(null)
        discovery.stop()
    }

    private fun setMode(useUsb: Boolean) {
        if (last?.running() == true && useUsb != usb) {
            toast("Stop first to switch between Wi-Fi and USB")
            return
        }
        usb = useUsb
        prefs.edit().putBoolean("usb", usb).apply()
        wifiPanel.visibility = if (usb) View.GONE else View.VISIBLE
        usbPanel.visibility = if (usb) View.VISIBLE else View.GONE
        paintSegment(R.id.mode_wifi, R.id.mode_wifi_icon, R.id.mode_wifi_text, !usb)
        paintSegment(R.id.mode_usb, R.id.mode_usb_icon, R.id.mode_usb_text, usb)
        if (usb) discovery.stop() else if (resumed) discovery.start()
        last?.let { onStatus(it) }
    }

    private fun paintSegment(box: Int, icon: Int, text: Int, on: Boolean) {
        findViewById<View>(box).setBackgroundResource(if (on) R.drawable.bg_segment_on else 0)
        val color = if (on) 0xFF16120F.toInt() else getColor(R.color.muted)
        findViewById<ImageView>(icon).setColorFilter(color)
        findViewById<TextView>(text).setTextColor(color)
    }

    private fun showPcs() {
        if (!::pcList.isInitialized) return
        pcList.removeAllViews()
        if (found.isEmpty()) {
            searchNote.text = "Looking for Clarus on this Wi-Fi… In Clarus on the PC, open the Phone mic page and turn on Let my phone connect."
            return
        }
        searchNote.text = "Tap your PC:"
        val chosen = host
        for (pc in found.values) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setBackgroundResource(R.drawable.bg_pc)
                setPadding((14 * dp).toInt(), 0, (14 * dp).toInt(), 0)
                isSelected = pc.address == chosen
            }
            val lp = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, (54 * dp).toInt()).apply {
                topMargin = (8 * dp).toInt()
            }

            row.addView(ImageView(this).apply {
                setImageResource(R.drawable.ic_computer)
                setColorFilter(getColor(if (row.isSelected) R.color.accent else R.color.muted))
            }, LinearLayout.LayoutParams((22 * dp).toInt(), (22 * dp).toInt()))

            row.addView(TextView(this).apply {
                text = pc.name
                setTextColor(getColor(R.color.text))
                textSize = 15f
            }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { leftMargin = (12 * dp).toInt() })

            row.addView(TextView(this).apply {
                text = pc.address
                setTextColor(getColor(R.color.muted))
                textSize = 12.5f
            })

            row.setOnClickListener {
                hostField.setText(pc.address)
                prefs.edit().putString("name_${pc.address}", pc.name).apply()
                if (codeField.length() < 4) codeField.requestFocus()
            }
            pcList.addView(row, lp)
        }
    }

    private fun toggle() {
        if (last?.running() == true) {
            startService(Intent(this, MicService::class.java).setAction(MicService.ACTION_STOP))
            return
        }
        if (!usb) {
            if (host.isEmpty()) {
                toast("Tap your PC, or type the address shown in Clarus"); hostField.requestFocus(); return
            }
            if (code.length != 4) {
                toast("Type the 4-digit code shown in Clarus"); codeField.requestFocus(); return
            }
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            val ask = if (Build.VERSION.SDK_INT >= 33)
                arrayOf(Manifest.permission.RECORD_AUDIO, Manifest.permission.POST_NOTIFICATIONS)
            else arrayOf(Manifest.permission.RECORD_AUDIO)
            requestPermissions(ask, ASK_MIC)
            return
        }
        start()
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, results: IntArray) {
        if (requestCode != ASK_MIC) return
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) start()
        else showMessage("Clarus Mic needs the microphone", "Allow the microphone for Clarus Mic in the phone's Settings, then tap the mic again.")
    }

    private fun start() {
        val i = Intent(this, MicService::class.java).setAction(MicService.ACTION_START)
            .putExtra(MicService.EXTRA_USB, usb)
            .putExtra(MicService.EXTRA_HOST, host)
            .putExtra(MicService.EXTRA_CODE, code)
            .putExtra(MicService.EXTRA_PHONE_CLEAN, phoneClean.isChecked)
        if (Build.VERSION.SDK_INT >= 26) startForegroundService(i) else startService(i)
    }

    override fun onStatus(status: MicService.Status) {
        last = status
        val pc = status.pc.ifEmpty { savedName(status.host) }
        mute.visibility = if (status.phase == MicService.Phase.LIVE) View.VISIBLE else View.GONE
        mute.text = if (status.muted) "Unmute" else "Mute"
        mic.contentDescription = if (status.running()) "Stop" else "Connect"
        when (status.phase) {
            MicService.Phase.CONNECTING -> {
                mic.look = MicButton.Look.WAITING
                showMessage("Connecting…", if (status.usb) "Looking for Clarus over the USB cable." else "Looking for Clarus at $pc.")
            }
            MicService.Phase.RETRYING -> {
                mic.look = MicButton.Look.WAITING
                showMessage("Waiting for Clarus…", if (status.usb)
                    "Check that the cable is plugged in, USB debugging is allowed, and the Phone mic page in Clarus says Ready."
                else "Check that Clarus is open, Let my phone connect is on, and both are on the same Wi-Fi.")
            }
            MicService.Phase.LIVE -> {
                mic.look = if (status.muted) MicButton.Look.MUTED else MicButton.Look.LIVE
                showMessage(if (status.muted) "Muted" else "Your phone is the mic",
                    (if (status.usb) "Sending by USB to " else "Sending over Wi-Fi to ") + pc + ". Tap the mic to stop.")
            }
            MicService.Phase.WRONG_CODE -> {
                mic.look = MicButton.Look.OFF
                showMessage("Wrong code", "Type the code shown in Clarus on the Phone mic page, then tap the mic again.")
                codeField.requestFocus()
            }
            MicService.Phase.REFUSED -> {
                mic.look = MicButton.Look.OFF
                showMessage("Clarus did not accept this phone", "Update Clarus on the PC and Clarus Mic on the phone, then try again.")
            }
            MicService.Phase.MIC_BUSY -> {
                mic.look = MicButton.Look.OFF
                showMessage("The mic is busy", "Another app is using the phone's mic, for example a call. Close it and tap the mic again.")
            }
            MicService.Phase.IDLE -> {
                mic.look = MicButton.Look.OFF
                showMessage("Ready", if (usb) "Plug the phone into your PC, then tap the mic." else "Pick your PC and type its code, then tap the mic.")
            }
        }
    }

    private fun savedName(host: String): String =
        if (host.isEmpty() || host == "127.0.0.1") "your PC" else prefs.getString("name_$host", host) ?: host

    override fun onLevel(peak: Float) = mic.setLevel(peak)

    private fun showMessage(head: String, body: String) {
        title.text = head
        detail.text = body
    }

    private fun toast(text: String) = Toast.makeText(this, text, Toast.LENGTH_SHORT).show()

    private inline fun EditText.afterChange(crossinline action: (String) -> Unit) {
        addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun afterTextChanged(s: Editable) = action(s.toString())
        })
    }

    companion object {
        private const val ASK_MIC = 1
        private const val SCAN = 3
    }
}
