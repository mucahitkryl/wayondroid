package com.hexadecinull.vineos.domain

import org.junit.Assert.assertEquals
import org.junit.Test

class FrameRatesTest {
    private val s22 = listOf(120.00001f, 96.00001f, 60.000004f, 48.000004f, 30.000002f, 24.000002f, 10f)

    @Test
    fun `offers only the rates the screen really shows`() {
        assertEquals(listOf(30, 60, 120), FrameRates.options(s22, 60))
        assertEquals(listOf(30, 60, 90), FrameRates.options(listOf(60f, 90f), 60))
    }

    @Test
    fun `60 Hz screens, rounding and unknown screens`() {
        assertEquals(listOf(30, 60), FrameRates.options(listOf(59.94f, 60f), 60))
        assertEquals(listOf(30, 60), FrameRates.options(emptyList(), 60))
    }

    @Test
    fun `keeps the rate the instance already has`() {
        assertEquals(listOf(30, 60, 90, 120), FrameRates.options(s22, 90))
    }
}
