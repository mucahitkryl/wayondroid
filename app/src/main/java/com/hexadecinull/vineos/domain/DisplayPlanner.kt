package com.hexadecinull.vineos.domain

import com.hexadecinull.vineos.data.models.GuestResolution
import com.hexadecinull.vineos.data.models.ScreenFit
import kotlin.math.roundToInt

data class DisplayPlan(val width: Int, val height: Int, val dpi: Int)

// Picks the size and density of the guest's screen from the phone's real screen
object DisplayPlanner {
    private const val TARGET_DP_WIDTH = 392
    private const val ALIGN = 8
    private const val MIN_SIDE = 240
    private const val STATUS_BAR_DP = 28

    fun plan(screenWidthPx: Int, screenHeightPx: Int, fit: ScreenFit, quality: GuestResolution): DisplayPlan {
        var shortSide = minOf(screenWidthPx, screenHeightPx).coerceAtLeast(MIN_SIDE)
        var longSide = maxOf(screenWidthPx, screenHeightPx).coerceAtLeast(MIN_SIDE * 16 / 9)
        if (fit == ScreenFit.KEEP_ASPECT) {
            // The biggest 9:16 rectangle that fits on the screen
            shortSide = minOf(shortSide, longSide * 9 / 16)
            longSide = shortSide * 16 / 9
        }

        if (longSide > quality.longSide) {
            val scale = quality.longSide.toDouble() / longSide
            longSide = quality.longSide
            shortSide = (shortSide * scale).toInt()
        }
        val w = (shortSide / ALIGN * ALIGN).coerceAtLeast(MIN_SIDE)
        val h = (longSide / ALIGN * ALIGN).coerceAtLeast(MIN_SIDE)
        val dpi = (w * 160.0 / TARGET_DP_WIDTH).toInt().coerceIn(120, 640)
        return DisplayPlan(w, h, dpi)
    }

    // How high the guest's status bar has to be for its middle to meet the
    // phone's camera, in the guest's pixels; 0 if its own height is enough.
    // The cutout reaches from the screen's top edge to below the camera, which
    // is round: its middle is half its width above the lower end. A cutout
    // wider than that is a notch, and its middle the cutout's.
    fun statusBarHeight(cutoutWidthPx: Int, cutoutHeightPx: Int, screenWidthPx: Int, screenHeightPx: Int, plan: DisplayPlan): Int {
        if (cutoutWidthPx <= 0 || cutoutHeightPx <= 0) return 0
        val middle = maxOf(cutoutHeightPx - cutoutWidthPx / 2.0, cutoutHeightPx / 2.0)
        val height = (2 * middle * plan.width / minOf(screenWidthPx, screenHeightPx)).roundToInt()
        val own = STATUS_BAR_DP * plan.dpi / 160
        return if (height > own) minOf(height, plan.height / 10) else 0
    }
}
