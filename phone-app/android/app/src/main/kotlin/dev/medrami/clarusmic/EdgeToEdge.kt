package dev.medrami.clarusmic

import android.app.Activity
import android.os.Build
import android.view.View
import android.view.WindowInsets

/**
 * From Android 15, apps that target Android 15 or newer are drawn under the status bar,
 * the navigation bar and the keyboard. This keeps each screen's content clear of them,
 * the way older Android versions did by themselves.
 */
object EdgeToEdge {

    /** Pads the screen's content so nothing sits under the system bars, a camera cut-out or the keyboard. */
    fun fit(activity: Activity) {
        if (Build.VERSION.SDK_INT < 35) return   // older versions keep the app clear of the bars already
        val content = activity.findViewById<View>(android.R.id.content)
        val start = Pad(content)
        content.setOnApplyWindowInsetsListener { view, insets ->
            val bars = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
            val ime = insets.getInsets(WindowInsets.Type.ime())
            // The content gets shorter while the keyboard is up, so the focused field scrolls into view
            view.setPadding(
                start.left + bars.left,
                start.top + bars.top,
                start.right + bars.right,
                start.bottom + maxOf(bars.bottom, ime.bottom)
            )
            WindowInsets.CONSUMED
        }
        content.requestApplyInsets()
    }

    /**
     * On tablets and wide windows Android 16 ignores the app's portrait lock, so keep
     * [view]'s content to a comfortable column instead of stretching it across the screen.
     */
    fun limitWidth(view: View, maxDp: Int) {
        val start = Pad(view)
        val max = (maxDp * view.resources.displayMetrics.density).toInt()
        view.addOnLayoutChangeListener { v, left, _, right, _, _, _, _, _ ->
            val extra = maxOf(0, (right - left - start.left - start.right - max) / 2)
            if (v.paddingLeft != start.left + extra || v.paddingRight != start.right + extra) {
                v.post { v.setPadding(start.left + extra, v.paddingTop, start.right + extra, v.paddingBottom) }
            }
        }
    }

    private class Pad(view: View) {
        val left = view.paddingLeft
        val top = view.paddingTop
        val right = view.paddingRight
        val bottom = view.paddingBottom
    }
}
