package dev.medrami.clarusmic

import android.app.Activity
import android.graphics.Typeface
import android.os.Bundle
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.style.LeadingMarginSpan
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/**
 * Shows the privacy policy or the terms of service from res/raw.
 * The text uses a tiny format: "# " starts a heading, "- " a bullet, any other line a paragraph.
 * tools/make_legal_pages.py turns the same files into web pages for Google Play.
 */
class LegalActivity : Activity() {

    private val dp get() = resources.displayMetrics.density

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        val which = intent.getStringExtra(EXTRA_WHICH) ?: PRIVACY
        val title = if (which == TERMS) "Terms of service" else "Privacy policy"
        val raw = if (which == TERMS) R.raw.terms else R.raw.privacy
        val text = resources.openRawResource(raw).bufferedReader(Charsets.UTF_8).use { it.readText() }

        val page = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            val p = (20 * dp).toInt()
            setPadding(p, (12 * dp).toInt(), p, (32 * dp).toInt())
        }

        val bar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        bar.addView(ImageView(this).apply {
            setImageResource(R.drawable.ic_close)
            setColorFilter(getColor(R.color.text))
            setBackgroundResource(R.drawable.bg_round_dark)
            val p = (10 * dp).toInt()
            setPadding(p, p, p, p)
            contentDescription = "Close"
            setOnClickListener { finish() }
        }, LinearLayout.LayoutParams((44 * dp).toInt(), (44 * dp).toInt()))
        bar.addView(TextView(this).apply {
            this.text = title
            setTextColor(getColor(R.color.text))
            textSize = 20f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setPadding((14 * dp).toInt(), 0, 0, 0)
        })
        page.addView(bar)

        page.addView(TextView(this).apply {
            this.text = "Clarus Mic"
            setTextColor(getColor(R.color.accent))
            textSize = 13f
            setPadding(0, (18 * dp).toInt(), 0, 0)
        })

        for (block in parse(text)) page.addView(block)

        setContentView(ScrollView(this).apply {
            isFillViewport = true
            isVerticalScrollBarEnabled = false
            addView(page, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        })
        EdgeToEdge.fit(this)
        EdgeToEdge.limitWidth(page, 640)
    }

    private fun parse(text: String): List<View> {
        val views = ArrayList<View>()
        var bullets: SpannableStringBuilder? = null
        fun flush() {
            bullets?.let { views.add(body(it, 6)) }
            bullets = null
        }
        for (line in text.lines().map { it.trim() }) {
            when {
                line.isEmpty() -> flush()
                line.startsWith("# ") -> {
                    flush()
                    views.add(TextView(this).apply {
                        this.text = line.removePrefix("# ")
                        setTextColor(getColor(R.color.text))
                        textSize = 16f
                        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
                        setPadding(0, (22 * dp).toInt(), 0, 0)
                    })
                }
                line.startsWith("- ") -> {
                    val b = bullets ?: SpannableStringBuilder().also { bullets = it }
                    if (b.isNotEmpty()) b.append("\n\n")
                    val start = b.length
                    b.append("•  ").append(line.removePrefix("- "))
                    b.setSpan(LeadingMarginSpan.Standard(0, (14 * dp).toInt()), start, b.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
                }
                else -> { flush(); views.add(body(line, 8)) }
            }
        }
        flush()
        return views
    }

    private fun body(text: CharSequence, top: Int) = TextView(this).apply {
        this.text = text
        setTextColor(getColor(R.color.muted))
        textSize = 14f
        setLineSpacing(0f, 1.2f)
        setPadding(0, (top * dp).toInt(), 0, 0)
    }

    companion object {
        const val EXTRA_WHICH = "which"
        const val PRIVACY = "privacy"
        const val TERMS = "terms"
    }
}
