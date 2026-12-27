package dev.medrami.clarusmic

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.hardware.Camera
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.os.VibrationEffect
import android.os.Vibrator
import android.provider.Settings
import android.view.Gravity
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.PlanarYUVLuminanceSource
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.qrcode.QRCodeReader
import java.util.EnumMap
import kotlin.math.abs
import kotlin.math.min

/**
 * Scans the QR code on the Phone mic page of Clarus and hands the link back.
 * Uses the plain camera API and ZXing, so it runs on Android 6 and up with no extra libraries.
 */
@Suppress("DEPRECATION")
class ScanActivity : Activity(), SurfaceHolder.Callback, Camera.PreviewCallback {

    private lateinit var preview: SurfaceView
    private lateinit var hint: TextView
    private lateinit var denied: View
    private var camera: Camera? = null
    private var surfaceReady = false
    private var previewW = 0
    private var previewH = 0
    @Volatile private var busy = false
    @Volatile private var done = false
    private var asked = false
    private var worker: HandlerThread? = null
    private var decoder: Handler? = null
    private val main = Handler(Looper.getMainLooper())
    private val reader = QRCodeReader()
    private val hints = EnumMap<DecodeHintType, Any>(DecodeHintType::class.java).apply {
        put(DecodeHintType.POSSIBLE_FORMATS, listOf(BarcodeFormat.QR_CODE))
        put(DecodeHintType.TRY_HARDER, true)
    }
    private val dp get() = resources.displayMetrics.density

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        asked = state?.getBoolean("asked") ?: false
        val root = FrameLayout(this).apply { setBackgroundColor(0xFF000000.toInt()) }

        preview = SurfaceView(this)
        preview.holder.addCallback(this)
        root.addView(preview, FrameLayout.LayoutParams(MATCH, MATCH, Gravity.CENTER))
        root.addView(AimView(this), FrameLayout.LayoutParams(MATCH, MATCH))

        hint = TextView(this).apply {
            text = "Point at the QR code on the Phone mic page of Clarus"
            setTextColor(0xFFF2F3F5.toInt())
            textSize = 15f
            gravity = Gravity.CENTER
            setPadding((32 * dp).toInt(), 0, (32 * dp).toInt(), (56 * dp).toInt())
        }
        root.addView(hint, FrameLayout.LayoutParams(MATCH, WRAP, Gravity.BOTTOM))

        val close = ImageView(this).apply {
            setImageResource(R.drawable.ic_close)
            setColorFilter(0xFFF2F3F5.toInt())
            setBackgroundResource(R.drawable.bg_round_dark)
            val p = (10 * dp).toInt()
            setPadding(p, p, p, p)
            contentDescription = "Close"
            setOnClickListener { finish() }
        }
        root.addView(close, FrameLayout.LayoutParams((44 * dp).toInt(), (44 * dp).toInt(), Gravity.TOP or Gravity.START).apply {
            leftMargin = (16 * dp).toInt(); topMargin = (24 * dp).toInt()
        })

        denied = deniedView()
        denied.visibility = View.GONE
        root.addView(denied, FrameLayout.LayoutParams(MATCH, MATCH))

        setContentView(root)
        EdgeToEdge.fit(this)
    }

    private fun deniedView(): View = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        gravity = Gravity.CENTER
        setBackgroundColor(getColor(R.color.bg))
        val pad = (32 * dp).toInt()
        setPadding(pad, pad, pad, pad)
        addView(TextView(context).apply {
            text = "Clarus Mic needs the camera to scan"
            setTextColor(getColor(R.color.text))
            textSize = 18f
            gravity = Gravity.CENTER
        })
        addView(TextView(context).apply {
            text = "Allow the camera for Clarus Mic in the phone's Settings. You can also go back and type the address and code."
            setTextColor(getColor(R.color.muted))
            textSize = 14f
            gravity = Gravity.CENTER
            setPadding(0, (8 * dp).toInt(), 0, (20 * dp).toInt())
        })
        addView(TextView(context).apply {
            text = "Open Settings"
            setTextColor(0xFF16120F.toInt())
            textSize = 15f
            gravity = Gravity.CENTER
            setBackgroundResource(R.drawable.bg_button_accent)
            setPadding((22 * dp).toInt(), 0, (22 * dp).toInt(), 0)
            setOnClickListener {
                startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)))
            }
        }, LinearLayout.LayoutParams(WRAP, (46 * dp).toInt()))
        addView(TextView(context).apply {
            text = "Go back"
            setTextColor(getColor(R.color.muted))
            textSize = 15f
            gravity = Gravity.CENTER
            setOnClickListener { finish() }
        }, LinearLayout.LayoutParams(WRAP, (46 * dp).toInt()).apply { topMargin = (6 * dp).toInt() })
    }

    override fun onResume() {
        super.onResume()
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            if (!asked) {
                asked = true
                requestPermissions(arrayOf(Manifest.permission.CAMERA), ASK_CAMERA)
            } else {
                denied.visibility = View.VISIBLE
            }
            return
        }
        denied.visibility = View.GONE
        worker = HandlerThread("clarus-scan").also { it.start(); decoder = Handler(it.looper) }
        openCamera()
    }

    override fun onSaveInstanceState(out: Bundle) {
        super.onSaveInstanceState(out)
        out.putBoolean("asked", asked)
    }

    override fun onPause() {
        super.onPause()
        closeCamera()
        worker?.quitSafely()
        worker = null
        decoder = null
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, results: IntArray) {
        // onResume runs again after the question and either opens the camera or explains
    }

    private fun openCamera() {
        if (camera != null) return
        try {
            val info = Camera.CameraInfo()
            var id = 0
            for (i in 0 until Camera.getNumberOfCameras()) {
                Camera.getCameraInfo(i, info)
                if (info.facing == Camera.CameraInfo.CAMERA_FACING_BACK) { id = i; break }
            }
            Camera.getCameraInfo(id, info)
            val cam = Camera.open(id)
            val p = cam.parameters
            val size = p.supportedPreviewSizes.minByOrNull { abs(it.width * it.height - 1280 * 720) }
            if (size != null) p.setPreviewSize(size.width, size.height)
            val modes = p.supportedFocusModes
            when {
                Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE in modes -> p.focusMode = Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE
                Camera.Parameters.FOCUS_MODE_AUTO in modes -> p.focusMode = Camera.Parameters.FOCUS_MODE_AUTO
            }
            cam.parameters = p
            previewW = cam.parameters.previewSize.width
            previewH = cam.parameters.previewSize.height
            cam.setDisplayOrientation(orientation(info))
            camera = cam
            fitPreview(info)
            if (surfaceReady) startPreview()
        } catch (e: Exception) {
            hint.text = "The camera is busy or not available. Go back and type the address and code instead."
        }
    }

    private fun orientation(info: Camera.CameraInfo): Int {
        val degrees = when (windowManager.defaultDisplay.rotation) {
            Surface.ROTATION_90 -> 90
            Surface.ROTATION_180 -> 180
            Surface.ROTATION_270 -> 270
            else -> 0
        }
        return (info.orientation - degrees + 360) % 360
    }

    // Keep the picture's shape: fill the screen and crop the edges
    private fun fitPreview(info: Camera.CameraInfo) {
        val turned = orientation(info) % 180 != 0
        val w = if (turned) previewH else previewW
        val h = if (turned) previewW else previewH
        val screenW = resources.displayMetrics.widthPixels
        val screenH = resources.displayMetrics.heightPixels
        if (w == 0 || h == 0) return
        val scale = maxOf(screenW.toFloat() / w, screenH.toFloat() / h)
        preview.layoutParams = FrameLayout.LayoutParams((w * scale).toInt(), (h * scale).toInt(), Gravity.CENTER)
    }

    private fun startPreview() {
        val cam = camera ?: return
        try {
            cam.setPreviewDisplay(preview.holder)
            cam.setPreviewCallback(this)
            cam.startPreview()
        } catch (e: Exception) {
            hint.text = "The camera could not start. Go back and type the address and code instead."
        }
    }

    private fun closeCamera() {
        camera?.let {
            it.setPreviewCallback(null)
            it.stopPreview()
            it.release()
        }
        camera = null
    }

    override fun onPreviewFrame(data: ByteArray?, cam: Camera?) {
        if (data == null || busy || done) return
        val d = decoder ?: return
        val w = previewW
        val h = previewH
        busy = true
        d.post {
            val text = decode(data, w, h)
            busy = false
            if (text != null) main.post { found(text) }
        }
    }

    private fun decode(data: ByteArray, w: Int, h: Int): String? {
        if (data.size < w * h) return null
        // Look at the middle square, where the aim frame is
        val side = min(w, h) * 4 / 5
        val source = PlanarYUVLuminanceSource(data, w, h, (w - side) / 2, (h - side) / 2, side, side, false)
        return try {
            reader.decode(BinaryBitmap(HybridBinarizer(source)), hints).text
        } catch (e: Exception) {
            null
        } finally {
            reader.reset()
        }
    }

    private fun found(text: String) {
        if (done) return
        if (PairLink.parse(text) == null) {
            hint.text = "That QR code is not from Clarus. Scan the one on the Phone mic page."
            return
        }
        done = true
        buzz()
        setResult(RESULT_OK, Intent().putExtra(EXTRA_LINK, text))
        finish()
    }

    private fun buzz() {
        try {
            val v = getSystemService(Context.VIBRATOR_SERVICE) as Vibrator
            if (Build.VERSION.SDK_INT >= 26) v.vibrate(VibrationEffect.createOneShot(40, VibrationEffect.DEFAULT_AMPLITUDE))
            else v.vibrate(40)
        } catch (ignored: Exception) {
        }
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        surfaceReady = true
        startPreview()
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surfaceReady = false
    }

    /** Dims the screen around a square with orange corners, where the QR code goes. */
    private class AimView(context: Context) : View(context) {
        private val dim = Paint().apply { color = 0x99000000.toInt() }
        private val corner = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0xFFF7782F.toInt()
            style = Paint.Style.STROKE
            strokeWidth = 4 * context.resources.displayMetrics.density
            strokeCap = Paint.Cap.ROUND
        }
        private val hole = Path()
        private val box = RectF()

        override fun onDraw(canvas: Canvas) {
            val d = resources.displayMetrics.density
            val side = min(width, height) * 0.68f
            box.set((width - side) / 2, (height - side) / 2 - 24 * d, (width + side) / 2, (height + side) / 2 - 24 * d)
            hole.reset()
            hole.fillType = Path.FillType.EVEN_ODD
            hole.addRect(0f, 0f, width.toFloat(), height.toFloat(), Path.Direction.CW)
            hole.addRoundRect(box, 18 * d, 18 * d, Path.Direction.CW)
            canvas.drawPath(hole, dim)
            val len = 34 * d
            val r = box
            canvas.drawLine(r.left, r.top + len, r.left, r.top, corner); canvas.drawLine(r.left, r.top, r.left + len, r.top, corner)
            canvas.drawLine(r.right - len, r.top, r.right, r.top, corner); canvas.drawLine(r.right, r.top, r.right, r.top + len, corner)
            canvas.drawLine(r.left, r.bottom - len, r.left, r.bottom, corner); canvas.drawLine(r.left, r.bottom, r.left + len, r.bottom, corner)
            canvas.drawLine(r.right - len, r.bottom, r.right, r.bottom, corner); canvas.drawLine(r.right, r.bottom, r.right, r.bottom - len, corner)
        }
    }

    companion object {
        const val EXTRA_LINK = "link"
        private const val ASK_CAMERA = 2
        private const val MATCH = ViewGroup.LayoutParams.MATCH_PARENT
        private const val WRAP = ViewGroup.LayoutParams.WRAP_CONTENT
    }
}
