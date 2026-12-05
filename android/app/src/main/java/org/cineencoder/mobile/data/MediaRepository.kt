// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.data

import android.content.ContentValues
import android.content.Context
import android.media.MediaMetadataRetriever
import android.net.Uri
import android.provider.MediaStore
import android.provider.OpenableColumns
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import org.cineencoder.mobile.model.SourceVideo
import org.cineencoder.mobile.model.OutputContainer
import org.cineencoder.mobile.export.FfmpegRuntime
import java.io.File
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

class MediaRepository(private val context: Context) {
    suspend fun inspect(uri: Uri): SourceVideo = withContext(Dispatchers.IO) {
        require(uri.scheme == "content") { "Only local document URIs are accepted" }
        var name = "video"
        var size = 0L
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use {
            if (it.moveToFirst()) {
                name = it.getString(0) ?: name
                size = if (it.isNull(1)) 0L else it.getLong(1).coerceAtLeast(0)
            }
        }
        val probed = try { FfmpegRuntime(context).probe(uri) }
            catch (error: kotlinx.coroutines.CancellationException) { throw error }
            catch (_: Exception) { null }
        if (probed != null) {
            val streams = probed.optJSONArray("streams")
            val entries = if (streams == null) emptyList() else (0 until streams.length()).map { streams.getJSONObject(it) }
            val video = entries.firstOrNull { it.optString("codec_type") == "video" }
            val audio = entries.firstOrNull { it.optString("codec_type") == "audio" }
            val duration = (probed.optJSONObject("format")?.optString("duration")?.toDoubleOrNull()?.times(1000))?.toLong() ?: 0L
            if (video != null && duration > 0) {
                var width = video.optInt("width")
                var height = video.optInt("height")
                val sideData = video.optJSONArray("side_data_list")
                var rotation = video.optJSONObject("tags")?.optDouble("rotate", 0.0) ?: 0.0
                if (sideData != null) for (index in 0 until sideData.length()) {
                    val side = sideData.getJSONObject(index)
                    if (side.has("rotation")) rotation = side.optDouble("rotation", 0.0)
                }
                if ((kotlin.math.abs(rotation).toInt() % 180) == 90) { val swap = width; width = height; height = swap }
                val rate = video.optString("avg_frame_rate").split('/')
                val fps = if (rate.size == 2) (rate[0].toFloatOrNull() ?: 0f) / (rate[1].toFloatOrNull() ?: 0f) else 30f
                if (width > 0 && height > 0) return@withContext SourceVideo(uri.toString(), name, size, duration, width, height,
                    fps.takeIf { it.isFinite() && it > 0 } ?: 30f, video.optString("codec_name"), audio?.optString("codec_name"),
                    audio?.optString("bit_rate")?.toIntOrNull() ?: 0, video.optString("color_transfer"))
            }
        }
        MediaMetadataRetriever().use { retriever ->
            retriever.setDataSource(context, uri)
            fun number(key: Int) = retriever.extractMetadata(key)?.toLongOrNull() ?: 0
            val rotation = number(MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION).toInt()
            var width = number(MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH).toInt()
            var height = number(MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT).toInt()
            if (rotation == 90 || rotation == 270) { val swap = width; width = height; height = swap }
            val duration = number(MediaMetadataRetriever.METADATA_KEY_DURATION)
            require(width > 0 && height > 0 && duration > 0) { "No readable video track" }
            val fps = retriever.extractMetadata(MediaMetadataRetriever.METADATA_KEY_CAPTURE_FRAMERATE)?.toFloatOrNull()
                ?.takeIf { it.isFinite() && it > 0 } ?: 30f
            SourceVideo(uri.toString(), name, size, duration, width, height, fps)
        }
    }

    suspend fun publish(file: File, sourceName: String, container: OutputContainer = OutputContainer.MP4, onPublished: (Uri) -> Unit): Uri = withContext(Dispatchers.IO) {
        val stamp = SimpleDateFormat("yyyyMMdd_HHmmss_SSS", Locale.ROOT).format(Date())
        val baseName = sourceName.substringBeforeLast('.').replace(Regex("[^\\p{L}\\p{N} _-]"), "_").take(80)
        val values = ContentValues().apply {
            put(MediaStore.Video.Media.DISPLAY_NAME, "${baseName}_cine_$stamp.${container.extension}")
            put(MediaStore.Video.Media.MIME_TYPE, container.mime)
            put(MediaStore.Video.Media.RELATIVE_PATH, "Movies/Cine Encoder")
            put(MediaStore.Video.Media.IS_PENDING, 1)
        }
        val resolver = context.contentResolver
        val uri = resolver.insert(MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY), values)
            ?: throw IOException("Cannot create a gallery entry")
        try {
            resolver.openOutputStream(uri, "w")?.use { output ->
                file.inputStream().use { input ->
                    val buffer = ByteArray(256 * 1024)
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val count = input.read(buffer)
                        if (count < 0) break
                        output.write(buffer, 0, count)
                    }
                    output.flush()
                }
            } ?: throw IOException("Cannot open the output file")
            currentCoroutineContext().ensureActive()
            val published = resolver.update(uri, ContentValues().apply { put(MediaStore.Video.Media.IS_PENDING, 0) }, null, null)
            if (published != 1) throw IOException("Cannot publish the output file")
            // Record the committed URI before crossing a cancellable dispatcher boundary.
            onPublished(uri)
            uri
        } catch (error: Throwable) {
            runCatching { resolver.delete(uri, null, null) }
            throw error
        }
    }
}
