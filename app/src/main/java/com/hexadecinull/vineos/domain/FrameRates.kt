package com.hexadecinull.vineos.domain

import kotlin.math.roundToInt

object FrameRates {
    private val FASTER = listOf(90, 120, 144, 165)

    /**
     * Guest frame rates to offer. Above 60, only those the screen has a mode for: at
     * 90 a 60/96/120 Hz screen runs at 60 and drops frames. A Galaxy S22 has a 96 Hz
     * mode too but does not use it for apps, so unusual rates are left out.
     */
    fun options(screenRates: List<Float>, current: Int): List<Int> {
        val screen = screenRates.map { it.roundToInt() }.toSet()
        return (listOf(30, 60) + FASTER.filter { it in screen } + current).distinct().sorted()
    }
}
