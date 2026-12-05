// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.model

import kotlin.math.ceil
import kotlin.math.min
import kotlin.math.roundToInt

enum class Preset { BALANCED, COMPACT, QUALITY, TARGET_SIZE }
enum class Resolution(val shortEdge: Int) { ORIGINAL(0), FULL_HD(1080), HD(720) }
enum class JobStatus { PENDING, RUNNING, SAVING, COMPLETED, FAILED, CANCELLED }

data class ExportSettings(
    val preset: Preset = Preset.BALANCED,
    val resolution: Resolution = Resolution.ORIGINAL,
    val targetSizeMb: Int = 25,
    val removeAudio: Boolean = false,
    val container: OutputContainer = OutputContainer.MP4,
    val videoCodec: VideoCodec = VideoCodec.H264,
    val audioCodec: AudioCodec = AudioCodec.AAC,
    val engine: EncodingEngine = EncodingEngine.AUTO,
)

data class SourceVideo(
    val uri: String,
    val name: String,
    val size: Long,
    val durationMs: Long,
    val width: Int,
    val height: Int,
    val frameRate: Float = 30f,
    val videoCodec: String? = null,
    val audioCodec: String? = null,
    val audioBitrate: Int = 0,
    val colorTransfer: String? = null,
)

data class ExportJob(
    val id: String,
    val source: SourceVideo,
    val settings: ExportSettings,
    val status: JobStatus = JobStatus.PENDING,
    val progress: Int = 0,
    val outputUri: String? = null,
    val outputSize: Long = 0,
    val error: String? = null,
    val createdAt: Long = System.currentTimeMillis(),
)

class StudioNotice(val message: String, val importedJobId: String? = null)

data class StudioState(
    val settings: ExportSettings = ExportSettings(),
    val jobs: List<ExportJob> = emptyList(),
    val isImporting: Boolean = false,
    val importTotal: Int = 0,
    val importChecked: Int = 0,
    val isProcessing: Boolean = false,
    val isPaused: Boolean = false,
    val notice: StudioNotice? = null,
    val capabilities: FormatCapabilities = FormatCapabilities(),
) {
    val pending get() = jobs.filter { it.status == JobStatus.PENDING }
    val completed get() = jobs.filter { it.status == JobStatus.COMPLETED }
    val active get() = jobs.firstOrNull { it.status == JobStatus.RUNNING || it.status == JobStatus.SAVING }
}

data class ExportPlan(val width: Int, val height: Int, val videoBitrate: Int, val estimatedBytes: Long)

object ExportPlanner {
    const val AUDIO_BITRATE = 128_000
    const val MIN_VIDEO_BITRATE = 150_000

    fun plan(source: SourceVideo, settings: ExportSettings): ExportPlan {
        require(source.durationMs > 0 && source.width > 0 && source.height > 0) { "Invalid video metadata" }
        require(settings.targetSizeMb in 1..2048) { "Invalid target size" }
        val shortEdge = min(source.width, source.height)
        val scale = if (settings.resolution == Resolution.ORIGINAL) 1.0
            else min(1.0, settings.resolution.shortEdge.toDouble() / shortEdge)
        fun even(value: Int) = ((value * scale).toInt() / 2 * 2).coerceAtLeast(2)
        val width = even(source.width)
        val height = even(source.height)
        val seconds = source.durationMs / 1000.0
        if (settings.videoCodec == VideoCodec.COPY) return ExportPlan(source.width, source.height, 0, source.size)
        val audioBitrate = if (settings.removeAudio) 0 else if (settings.audioCodec == AudioCodec.COPY) source.audioBitrate.coerceAtLeast(AUDIO_BITRATE) else settings.audioCodec.bitrate
        val bitrate = if (settings.preset == Preset.TARGET_SIZE && settings.videoCodec.usesTargetBitrate) {
            // Leave room for the container and bitrate variation. This is an estimate,
            // not a hard size limit: hardware encoders may overshoot their target.
            val usableBitsPerMiB = 1024.0 * 1024.0 * 8.0 * 0.94
            val budget = settings.targetSizeMb * usableBitsPerMiB / seconds - audioBitrate
            if (budget < MIN_VIDEO_BITRATE) {
                val minimum = ceil((MIN_VIDEO_BITRATE + audioBitrate) * seconds / usableBitsPerMiB).toInt()
                throw TargetSizeException(minimum)
            }
            budget.coerceAtMost(40_000_000.0).roundToInt()
        } else {
            val factor = when (settings.preset) {
                Preset.COMPACT -> 0.045
                Preset.QUALITY -> 0.12
                else -> 0.075
            }
            val fps = if (source.frameRate.isFinite()) source.frameRate.coerceIn(1f, 60f) else 30f
            (width.toDouble() * height * fps * factor).roundToInt().coerceIn(250_000, 40_000_000)
        }
        return ExportPlan(width, height, bitrate, if (!settings.videoCodec.usesTargetBitrate) 0 else ((bitrate.toLong() + audioBitrate) * seconds / 8).toLong())
    }
}
