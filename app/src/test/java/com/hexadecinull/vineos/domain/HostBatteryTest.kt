package com.hexadecinull.vineos.domain

import com.google.common.truth.Truth.assertThat
import org.junit.Test

class HostBatteryTest {
    @Test
    fun `tells the guest the level, state and charger`() {
        val command = HostBattery(percent = 77, status = 2, plugged = 2, temperature = 310).guestCommand()
        assertThat(command.split("; ")).containsExactly(
            "cmd battery set present 1",
            "cmd battery set level 77",
            "cmd battery set status 2",
            "cmd battery set ac 0",
            "cmd battery set usb 1",
            "cmd battery set wireless 0",
            "cmd battery set temp 310",
        ).inOrder()
    }
}
