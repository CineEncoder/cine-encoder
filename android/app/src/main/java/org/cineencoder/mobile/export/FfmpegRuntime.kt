// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import android.content.Context
import android.content.res.AssetFileDescriptor
import android.media.MediaCodecList
import android.net.Uri
import android.system.Os
import android.system.OsConstants
import kotlinx.coroutines.*
import org.cineencoder.mobile.model.*
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.UUID

class FfmpegRuntime(private val context: Context) {
    private class ProcessFailure(val code: Int, message: String) :
        IOException("FFmpeg exited with code $code: $message")

    private val directory get() = File(context.applicationInfo.nativeLibraryDir)
    private fun executable(probe: Boolean = false) = File(directory, if (probe) "libcine_ffprobe.so" else "libcine_ffmpeg.so")

    suspend fun capabilities(): FormatCapabilities = withContext(Dispatchers.IO) {
        val systemCodecs = runCatching {
            val types = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filter { it.isEncoder }.flatMap { it.supportedTypes.toList() }
            buildSet { if ("video/avc" in types) add(VideoCodec.H264); if ("video/hevc" in types) add(VideoCodec.HEVC) }
        }.getOrDefault(setOf(VideoCodec.H264))
        if (!executable().canExecute() || !executable(true).canExecute()) return@withContext FormatCapabilities(systemVideo = systemCodecs)
        try {
            val encoders = FfmpegCommands.encoderNames(execute(listOf("-hide_banner", "-encoders")))
            val muxers = FfmpegCommands.muxerNames(execute(listOf("-hide_banner", "-muxers")))
            FormatCapabilities(encoders.isNotEmpty() && muxers.isNotEmpty(), encoders, muxers, systemCodecs)
        } catch (error: CancellationException) { throw error }
        catch (_: Exception) { FormatCapabilities(systemVideo = systemCodecs) }
    }

    suspend fun probe(uri: Uri): JSONObject {
        check(executable(true).canExecute()) { "FFprobe is unavailable" }
        return withInput(uri) { input, redirect ->
            JSONObject(execute(FfmpegCommands.probe(input), probe = true, input = redirect))
        }
    }

    suspend fun export(job: ExportJob, output: File, onProgress: (Int) -> Unit) = withInput(Uri.parse(job.source.uri)) { input, redirect ->
        val arguments = FfmpegCommands.export(job, input, output.absolutePath)
        val progress: (String) -> Unit = { line ->
            if (line.startsWith("out_time_us=")) line.substringAfter('=').toLongOrNull()?.let { microseconds ->
                onProgress((microseconds / 10.0 / job.source.durationMs).toInt().coerceIn(0, 99))
            }
        }
        try {
            execute(arguments, input = redirect, capture = false, onLine = progress)
        } catch (error: ProcessFailure) {
            if (job.settings.videoCodec != VideoCodec.AV1 || error.code != 128 + OsConstants.SIGILL) throw error
            onProgress(0)
            val encoders = FfmpegCommands.encoderNames(execute(listOf("-hide_banner", "-encoders")))
            if ("libsvtav1" in encoders) {
                val fallback = FfmpegCommands.export(job, input, output.absolutePath, videoEncoder = "libsvtav1")
                try {
                    execute(fallback, input = redirect, capture = false, onLine = progress)
                } catch (fallbackError: ProcessFailure) {
                    throw IOException("AV1: libaom failed with SIGILL. SVT-AV1: ${fallbackError.message}", fallbackError)
                }
            } else {
                execute(listOf("-cpuflags", "0") + arguments, input = redirect, capture = false,
                    aomCompatibility = true, onLine = progress)
            }
        }
        Unit
    }

    private suspend fun <T> withInput(uri: Uri, action: suspend (String, File?) -> T): T = withContext(Dispatchers.IO) {
        val descriptor = context.contentResolver.openAssetFileDescriptor(uri, "r") ?: throw IOException("Cannot open the source video")
        descriptor.use {
            val size = descriptor.parcelFileDescriptor.statSize
            val seekable = runCatching { Os.lseek(descriptor.fileDescriptor, 0, OsConstants.SEEK_CUR); true }.getOrDefault(false)
            if (descriptor.startOffset == 0L && size > 0 && seekable &&
                (descriptor.declaredLength == AssetFileDescriptor.UNKNOWN_LENGTH || descriptor.declaredLength == size)) {
                // ProcessBuilder opens this descriptor in the parent, then redirects it
                // to child stdin. The child can seek its own descriptor through procfs.
                try {
                    return@withContext action("/proc/self/fd/0", File("/proc/self/fd/${descriptor.parcelFileDescriptor.fd}"))
                } catch (error: IOException) {
                    // Some scoped-storage providers allow reading their granted FD,
                    // but forbid reopening it through procfs. Copy through that grant.
                    val message = error.message.orEmpty()
                    if (!message.contains("/proc/self/fd/") && !message.contains("Permission denied", ignoreCase = true)) throw error
                }
            }
            if (seekable) Os.lseek(descriptor.fileDescriptor, 0, OsConstants.SEEK_SET)
            val temporary = File(context.cacheDir, "exports/source-${UUID.randomUUID()}").apply { parentFile?.mkdirs() }
            try {
                descriptor.createInputStream().use { source -> temporary.outputStream().use { target ->
                    val buffer = ByteArray(256 * 1024)
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val read = source.read(buffer)
                        if (read < 0) break
                        target.write(buffer, 0, read)
                    }
                } }
                action(temporary.absolutePath, null)
            } finally { temporary.delete() }
        }
    }

    private suspend fun execute(arguments: List<String>, probe: Boolean = false, input: File? = null,
        capture: Boolean = true, aomCompatibility: Boolean = false,
        onLine: (String) -> Unit = {}): String = withContext(Dispatchers.IO) {
        val binary = executable(probe)
        check(binary.canExecute()) { "Extended formats require a 64-bit Android device" }
        val builder = ProcessBuilder(listOf(binary.absolutePath) + arguments).redirectErrorStream(true)
        builder.environment()["LD_LIBRARY_PATH"] = directory.absolutePath
        if (aomCompatibility) builder.environment()["AOM_SIMD_CAPS_MASK"] = "0"
        input?.let { builder.redirectInput(it) }
        val process = builder.start()
        coroutineScope {
            val stopOnCancel = launch(Dispatchers.IO, start = CoroutineStart.UNDISPATCHED) {
                try { awaitCancellation() } finally { process.destroy(); if (process.isAlive) process.destroyForcibly() }
            }
            val output = StringBuilder()
            val errors = ArrayDeque<String>()
            try {
                process.inputStream.bufferedReader().useLines { lines -> lines.forEach { line ->
                    currentCoroutineContext().ensureActive()
                    onLine(line)
                    if (capture && output.length < 1024 * 1024) output.appendLine(line)
                    if (!line.contains('=') && line.isNotBlank()) { errors.addLast(line.take(500)); if (errors.size > 5) errors.removeFirst() }
                } }
                val code = process.waitFor()
                currentCoroutineContext().ensureActive()
                if (code != 0) throw ProcessFailure(code, errors.joinToString("\n").ifEmpty {
                    if (code == 128 + OsConstants.SIGILL) "Illegal CPU instruction (SIGILL)" else "No diagnostic output"
                })
                output.toString()
            } finally {
                stopOnCancel.cancel()
                runCatching { process.inputStream.close() }
                runCatching { process.outputStream.close() }
                runCatching { process.errorStream.close() }
                if (process.isAlive) runCatching { process.destroyForcibly() }
            }
        }
    }
}
