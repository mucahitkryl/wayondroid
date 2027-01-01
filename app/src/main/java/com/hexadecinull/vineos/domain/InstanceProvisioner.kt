package com.hexadecinull.vineos.domain

import android.content.Context
import android.os.StatFs
import dagger.hilt.android.qualifiers.ApplicationContext
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import java.util.zip.ZipFile
import javax.inject.Inject
import javax.inject.Singleton
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

data class ProvisionProgress(val fraction: Float, val step: String)

data class VromManifest(val supportedAbis: List<String>, val sha256: Map<String, String>) {
    // True when the ROM only has 32-bit ARM userspace
    val isArm32Only: Boolean get() = supportedAbis.isNotEmpty() &&
        supportedAbis.none { it == "arm64-v8a" } &&
        supportedAbis.any { it.startsWith("armeabi") }

    companion object {
        fun parse(text: String): VromManifest {
            val root = Json.parseToJsonElement(text).jsonObject
            return VromManifest(
                supportedAbis = root["supportedAbis"]?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty(),
                sha256 = root["sha256"]?.jsonObject?.mapValues { it.value.jsonPrimitive.content }.orEmpty(),
            )
        }
    }
}

// Unpacks a .vrom into a new instance directory. The guest's own kernel entry is skipped, guests run on the phone's kernel.
@Singleton
class InstanceProvisioner @Inject constructor(@ApplicationContext private val context: Context) {
    val instancesDir: File = File(context.filesDir, "instances").also { it.mkdirs() }

    fun instanceDir(instanceId: String): File = File(instancesDir, instanceId)

    fun freeBytes(): Long = runCatching { StatFs(instancesDir.path).availableBytes }.getOrDefault(0L)

    suspend fun create(vrom: File, instanceId: String, onProgress: (ProvisionProgress) -> Unit): Result<File> =
        withContext(Dispatchers.IO) {
            val dir = instanceDir(instanceId)
            var created = false
            try {
                ZipFile(vrom).use { zip ->
                    val archive = VromArchive.read(zip)
                    val total = archive.payloadBytes
                    val free = StatFs(instancesDir.path).availableBytes
                    if (total > free - SAFETY_BYTES) {
                        throw IOException("Not enough free storage. The ROM needs ${total / MB} MB and only ${free / MB} MB are free.")
                    }
                    if (dir.exists()) throw IOException("The instance folder already exists")
                    if (!dir.mkdir()) throw IOException("Could not create the instance folder")
                    created = true

                    File(dir, VromArchive.MANIFEST).writeText(archive.manifestText)
                    var done = 0L
                    var lastReport = 0L
                    for ((name, entry) in archive.payload) {
                        val target = File(dir, name)
                        val tmp = File(dir, "$name.part")
                        val digest = MessageDigest.getInstance("SHA-256")
                        var remaining = entry.size
                        zip.getInputStream(entry).use { input ->
                            tmp.outputStream().buffered(BUFFER).use { out ->
                                val buf = ByteArray(BUFFER)
                                while (true) {
                                    val n = input.read(buf)
                                    if (n < 0) break
                                    ensureActive()
                                    if (n > remaining) throw IOException("$name exceeds its declared size")
                                    digest.update(buf, 0, n)
                                    out.write(buf, 0, n)
                                    remaining -= n
                                    done += n
                                    if (done - lastReport >= REPORT_STEP || done == total) {
                                        lastReport = done
                                        onProgress(ProvisionProgress(done.toFloat() / total, "Unpacking $name"))
                                    }
                                }
                            }
                        }
                        if (remaining != 0L) throw IOException("$name is shorter than its declared size")
                        archive.verifyChecksum(name, digest.digest())
                        if (!tmp.renameTo(target)) throw IOException("Could not finish writing $name")
                    }
                }
                Result.success(dir)
            } catch (e: Exception) {
                if (created) dir.deleteRecursively()
                if (e is kotlinx.coroutines.CancellationException) throw e
                Result.failure(e)
            }
        }

    fun readManifest(instanceDir: File): VromManifest {
        val f = File(instanceDir, VromArchive.MANIFEST)
        return runCatching { VromManifest.parse(f.readText()) }.getOrDefault(VromManifest(emptyList(), emptyMap()))
    }

    companion object {
        private const val BUFFER = 256 * 1024
        private const val REPORT_STEP = 4L * 1024 * 1024
        private const val MB = 1024L * 1024L
        private const val SAFETY_BYTES = 256L * MB
    }
}
