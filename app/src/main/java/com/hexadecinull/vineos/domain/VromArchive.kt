package com.hexadecinull.vineos.domain

import java.io.DataInputStream
import java.io.IOException
import java.util.zip.ZipEntry
import java.util.zip.ZipFile

internal class VromArchive private constructor(
    val manifestText: String,
    val payload: Map<String, ZipEntry>,
    private val checksums: Map<String, String>,
) {
    val payloadBytes: Long = payload.values.fold(0L) { size, entry ->
        if (entry.size > Long.MAX_VALUE - size) throw IOException("ROM image sizes exceed the supported limit")
        size + entry.size
    }

    fun verifyChecksum(name: String, digest: ByteArray) {
        val actual = digest.joinToString("") { "%02x".format(it) }
        if (!actual.equals(checksums.getValue(name), ignoreCase = true)) {
            throw IOException("$name is damaged (checksum mismatch). Download the ROM again.")
        }
    }

    companion object {
        const val MANIFEST = "manifest.json"
        private const val MAX_MANIFEST_BYTES = 64 * 1024L
        private val PAYLOAD_NAMES = setOf("ramdisk.img", "vendor.img", "system.img")
        private val SHA256 = Regex("[0-9a-fA-F]{64}")

        fun read(zip: ZipFile): VromArchive {
            val entries = mutableMapOf<String, ZipEntry>()
            for (entry in zip.entries().asSequence()) {
                val name = entry.name
                if (name != MANIFEST && name !in PAYLOAD_NAMES) continue
                if (entries.put(name, entry) != null) throw IOException("Duplicate entry $name in ROM archive")
            }

            val manifestEntry = entries.remove(MANIFEST) ?: throw IOException("This ROM file has no $MANIFEST")
            if (manifestEntry.size !in 1L..MAX_MANIFEST_BYTES) throw IOException("Invalid ROM manifest size")
            val manifestBytes = ByteArray(manifestEntry.size.toInt())
            DataInputStream(zip.getInputStream(manifestEntry)).use { input ->
                input.readFully(manifestBytes)
                if (input.read() != -1) throw IOException("ROM manifest exceeds its declared size")
            }
            val manifestText = manifestBytes.decodeToString()
            val manifest = try {
                VromManifest.parse(manifestText)
            } catch (e: IllegalArgumentException) {
                throw IOException("Invalid ROM manifest", e)
            }

            if ("system.img" !in entries) throw IOException("This ROM file has no system.img")
            for ((name, entry) in entries) {
                if (entry.size <= 0) throw IOException("Invalid image size for $name")
                if (manifest.sha256[name]?.matches(SHA256) != true) {
                    throw IOException("Missing or invalid SHA-256 checksum for $name")
                }
            }
            return VromArchive(manifestText, entries, manifest.sha256)
        }
    }
}
