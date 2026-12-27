package dev.medrami.clarusmic

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.util.AttributeSet
import android.view.View
import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.min

/** The big round button: a mic in a circle, with a ring that follows the voice level. */
class MicButton(context: Context, attrs: AttributeSet?) : View(context, attrs) {

    enum class Look { OFF, WAITING, LIVE, MUTED }

    private val dp = resources.displayMetrics.density
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val ring = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 3 * dp }
    private val level = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; strokeWidth = 6 * dp; strokeCap = Paint.Cap.ROUND
    }
    private val box = RectF()
    private val mic = context.getDrawable(R.drawable.ic_mic)!!.mutate()
    private val micOff = context.getDrawable(R.drawable.ic_mic_off)!!.mutate()
    private var shown = 0f
    private var target = 0f
    private var spin = 0f

    var look = Look.OFF
        set(value) {
            if (value == field) return
            field = value
            if (value != Look.LIVE) target = 0f
            invalidate()
        }

    init {
        isClickable = true
        isFocusable = true
    }

    /** Peak level from 0 to 1. */
    fun setLevel(peak: Float) {
        // Show it on a dB-like scale so normal speech fills about half the ring
        val db = if (peak <= 0.0001f) -80f else 20 * log10(peak)
        target = ((db + 60f) / 60f).coerceIn(0f, 1f)
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        val cx = w / 2
        val cy = h / 2
        val r = min(w, h) / 2
        val accent = context.getColor(R.color.accent)
        val line = context.getColor(R.color.line)
        val bad = context.getColor(R.color.bad)

        shown += (target - shown) * if (target > shown) 0.5f else 0.15f

        // Outer track and the level arc
        val inset = 6 * dp
        box.set(cx - r + inset, cy - r + inset, cx + r - inset, cy + r - inset)
        ring.color = line
        canvas.drawOval(box, ring)
        if (look == Look.LIVE && shown > 0.01f) {
            level.color = accent
            canvas.drawArc(box, -90f, 360 * shown, false, level)
        } else if (look == Look.WAITING) {
            level.color = accent
            spin = (spin + 6) % 360
            canvas.drawArc(box, spin - 90, 70f, false, level)
        }

        // The button itself
        val inner = r - 18 * dp
        fill.color = if (look == Look.LIVE) accent else context.getColor(R.color.field)
        canvas.drawCircle(cx, cy, inner, fill)
        if (look != Look.LIVE) {
            ring.color = if (look == Look.MUTED) bad else line
            canvas.drawCircle(cx, cy, inner, ring)
        }

        val icon = if (look == Look.MUTED) micOff else mic
        val half = inner * 0.4f
        icon.setTint(when (look) {
            Look.LIVE -> 0xFF16120F.toInt()
            Look.MUTED -> bad
            else -> context.getColor(R.color.text)
        })
        icon.setBounds((cx - half).toInt(), (cy - half).toInt(), (cx + half).toInt(), (cy + half).toInt())
        icon.draw(canvas)

        if (look == Look.WAITING || abs(target - shown) > 0.005f) postInvalidateOnAnimation()
    }
}
