// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import android.content.Context
import android.net.Uri
import android.os.Handler
import android.os.Looper
import androidx.media3.common.MediaItem
import androidx.core.net.toUri
import androidx.media3.common.MimeTypes
import androidx.media3.common.audio.AudioProcessor
import androidx.media3.common.util.UnstableApi
import androidx.media3.effect.Presentation
import androidx.media3.transformer.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import org.cineencoder.mobile.data.MediaRepository
import org.cineencoder.mobile.model.*
import java.io.File
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

@UnstableApi
class VideoExporter(private val context: Context, private val media: MediaRepository) {
    data class Result(val uri: Uri, val size: Long)

    suspend fun export(job: ExportJob, capabilities: FormatCapabilities, onProgress: (Int) -> Unit, onSaving: () -> Unit, onPublished: (Result) -> Unit): Result {
        check(FormatCatalog.available(job.settings, capabilities)) { context.getString(org.cineencoder.mobile.R.string.format_unavailable) }
        check(FormatCatalog.copyCompatible(job.settings, job.source)) { context.getString(org.cineencoder.mobile.R.string.copy_incompatible) }
        val plan = ExportPlanner.plan(job.source, job.settings)
        val directory = File(context.cacheDir, "exports").apply { mkdirs() }
        val output = File.createTempFile("cine-", ".${job.settings.container.extension}", directory)
        // Transformer creates its output. Reserve a unique name, then release the empty file.
        check(output.delete()) { "Cannot prepare export file" }
        try {
            if (FormatCatalog.usesSystem(job.settings, capabilities)) {
                try { transform(job, output, plan.height, plan.videoBitrate, onProgress) }
                catch (error: kotlinx.coroutines.CancellationException) { throw error }
                catch (error: Exception) {
                    if (job.settings.engine != EncodingEngine.AUTO || !FormatCatalog.available(job.settings.copy(engine = EncodingEngine.SOFTWARE), capabilities)) throw error
                    withContext(Dispatchers.IO) { output.delete() }
                    onProgress(0)
                    FfmpegRuntime(context).export(job, output, onProgress)
                }
            } else FfmpegRuntime(context).export(job, output, onProgress)
            onSaving()
            val size = withContext(Dispatchers.IO) { output.length().also { check(it > 0) { "Empty export" } } }
            val uri = media.publish(output, job.source.name, job.settings.container) { onPublished(Result(it, size)) }
            return Result(uri, size)
        } finally {
            withContext(kotlinx.coroutines.NonCancellable + Dispatchers.IO) { output.delete() }
        }
    }

    private suspend fun transform(job: ExportJob, output: File, height: Int, bitrate: Int, onProgress: (Int) -> Unit) =
        withContext(Dispatchers.Main.immediate) {
            suspendCancellableCoroutine<Unit> { continuation ->
                val handler = Handler(Looper.getMainLooper())
                val videoSettings = VideoEncoderSettings.Builder().setBitrate(bitrate).build()
                val audioSettings = AudioEncoderSettings.Builder().setBitrate(ExportPlanner.AUDIO_BITRATE).build()
                val encoderFactory = DefaultEncoderFactory.Builder(context)
                    .setRequestedVideoEncoderSettings(videoSettings)
                    .setRequestedAudioEncoderSettings(audioSettings)
                    .setEnableFallback(false)
                    .build()
                lateinit var poll: Runnable
                val transformer = Transformer.Builder(context)
                    .setVideoMimeType(if (job.settings.videoCodec == VideoCodec.HEVC) MimeTypes.VIDEO_H265 else MimeTypes.VIDEO_H264)
                    .setAudioMimeType(MimeTypes.AUDIO_AAC)
                    .setEncoderFactory(encoderFactory)
                    .addListener(object : Transformer.Listener {
                        override fun onCompleted(composition: Composition, exportResult: ExportResult) {
                            handler.removeCallbacks(poll)
                            if (continuation.isActive) continuation.resume(Unit)
                        }
                        override fun onError(composition: Composition, exportResult: ExportResult, exportException: ExportException) {
                            handler.removeCallbacks(poll)
                            if (continuation.isActive) continuation.resumeWithException(exportException)
                        }
                    }).build()
                val holder = ProgressHolder()
                poll = Runnable {
                    if (continuation.isActive) {
                        if (transformer.getProgress(holder) == Transformer.PROGRESS_STATE_AVAILABLE) onProgress(holder.progress.coerceIn(0, 99))
                        handler.postDelayed(poll, 350)
                    }
                }
                continuation.invokeOnCancellation {
                    // Cancellation can arrive on any thread; Media3 must stay on its application looper.
                    if (Looper.myLooper() == handler.looper) { handler.removeCallbacks(poll); transformer.cancel() }
                    else handler.post { handler.removeCallbacks(poll); transformer.cancel() }
                }
                try {
                    val edited = EditedMediaItem.Builder(MediaItem.fromUri(job.source.uri.toUri()))
                        .setRemoveAudio(job.settings.removeAudio)
                        .setEffects(Effects(emptyList<AudioProcessor>(), listOf(Presentation.createForHeight(height))))
                        .build()
                    val composition = Composition.Builder(EditedMediaItemSequence(edited))
                        .setHdrMode(Composition.HDR_MODE_TONE_MAP_HDR_TO_SDR_USING_OPEN_GL).build()
                    transformer.start(composition, output.absolutePath)
                    handler.post(poll)
                } catch (error: Exception) {
                    handler.removeCallbacks(poll)
                    transformer.cancel()
                    if (continuation.isActive) continuation.resumeWithException(error)
                }
            }
        }
}
