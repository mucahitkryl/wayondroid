package com.hexadecinull.vineos.domain

import java.io.IOException
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class VromArchiveTest {
    @get:Rule
    val folder = TemporaryFolder()

    @Test
    fun `accepts a rootless package with a checksum for each image`() {
        val manifest = """{"sha256":{"system.img":"${"A".repeat(64)}","vendor.img":"${"b".repeat(64)}"}}"""
        withArchive(manifest, "system.img" to "system", "vendor.img" to "vendor") { zip ->
            val archive = VromArchive.read(zip)
            assertEquals(setOf("system.img", "vendor.img"), archive.payload.keys)
            assertEquals(12L, archive.payloadBytes)
        }
    }

    @Test
    fun `rejects images with missing or malformed checksums`() {
        for (manifest in listOf("{}", """{"sha256":{"system.img":"${"z".repeat(64)}"}}""")) {
            withArchive(manifest, "system.img" to "system") { zip ->
                assertThrows(IOException::class.java) { VromArchive.read(zip) }
            }
        }
    }

    @Test
    fun `rejects a malformed or oversized manifest`() {
        for (manifest in listOf("[]", " ".repeat(64 * 1024 + 1))) {
            withArchive(manifest, "system.img" to "system") { zip ->
                assertThrows(IOException::class.java) { VromArchive.read(zip) }
            }
        }
    }

    @Test
    fun `rejects image bytes that differ from the checksum`() {
        val digest = MessageDigest.getInstance("SHA-256")
        val expected = digest.digest("system".toByteArray())
        val checksum = expected.joinToString("") { "%02X".format(it) }
        withArchive("""{"sha256":{"system.img":"$checksum"}}""", "system.img" to "tampered") { zip ->
            val archive = VromArchive.read(zip)
            archive.verifyChecksum("system.img", expected)
            val actual = zip.getInputStream(archive.payload.getValue("system.img")).use { digest.digest(it.readBytes()) }
            assertThrows(IOException::class.java) { archive.verifyChecksum("system.img", actual) }
        }
    }

    private fun withArchive(manifest: String, vararg images: Pair<String, String>, test: (ZipFile) -> Unit) {
        val file = folder.newFile()
        ZipOutputStream(file.outputStream()).use { zip ->
            for ((name, content) in listOf("manifest.json" to manifest) + images) {
                zip.putNextEntry(ZipEntry(name))
                zip.write(content.toByteArray())
                zip.closeEntry()
            }
        }
        ZipFile(file).use(test)
    }
}
