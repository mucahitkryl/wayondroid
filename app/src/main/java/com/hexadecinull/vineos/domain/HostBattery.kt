package com.hexadecinull.vineos.domain

import android.content.Intent
import android.os.BatteryManager

// The phone's battery, as the guest's battery service takes it
data class HostBattery(val percent: Int, val status: Int, val plugged: Int, val temperature: Int) {
    // The guest has no battery HAL: these are the service's own test commands
    fun guestCommand(): String =
        listOf(
            "present 1",
            "level $percent",
            "status $status",
            "ac ${flag(BatteryManager.BATTERY_PLUGGED_AC)}",
            "usb ${flag(BatteryManager.BATTERY_PLUGGED_USB)}",
            "wireless ${flag(BatteryManager.BATTERY_PLUGGED_WIRELESS)}",
            "temp $temperature",
        ).joinToString("; ") { "cmd battery set $it" }

    private fun flag(source: Int) = if (plugged and source != 0) 1 else 0

    companion object {
        // Null for a phone without a battery. The temperature, in tenths of a degree,
        // is rounded to whole degrees so that it alone rarely causes an update.
        fun from(intent: Intent): HostBattery? {
            val level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, -1)
            val scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, -1)
            if (level < 0 || scale <= 0 || !intent.getBooleanExtra(BatteryManager.EXTRA_PRESENT, true)) return null
            return HostBattery(
                percent = (level * 100 / scale).coerceIn(0, 100),
                status = intent.getIntExtra(BatteryManager.EXTRA_STATUS, BatteryManager.BATTERY_STATUS_UNKNOWN),
                plugged = intent.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0),
                temperature = intent.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) / 10 * 10,
            )
        }
    }
}
