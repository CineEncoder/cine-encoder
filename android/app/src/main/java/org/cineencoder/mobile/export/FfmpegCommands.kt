// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import org.cineencoder.mobile.model.*
import java.util.Locale

object FfmpegCommands {
    fun export(job: ExportJob, input: String, output: String): List<String> =
        export(job, input, output, job.settings.videoCodec.encoder)

    fun export(job: ExportJob, input: String, output: String, videoEncoder: String): List<String> {
        val settings = job.settings
        require(settings == FormatCatalog.normalize(settings)) { "Incompatible container and codec settings" }
        val plan = ExportPlanner.plan(job.source, settings)
        val args = mutableListOf("-hide_banner", "-nostdin", "-v", "warning", "-nostats", "-progress", "pipe:1", "-y", "-protocol_whitelist", "file,pipe,crypto,data",
            "-probesize", "33554432", "-analyzeduration", "30000000", "-i", input,
            "-map", "0:v:0", "-map_metadata", "0", "-map_chapters", "-1")
        if (!settings.removeAudio) args += listOf("-map", "0:a:0?")
        args += listOf("-sn", "-dn", "-c:v", videoEncoder)
        if (settings.videoCodec != VideoCodec.COPY) {
            val filters = mutableListOf<String>()
            if (job.source.colorTransfer in listOf("smpte2084", "arib-std-b67")) {
                filters += "zscale=t=linear:npl=100,format=gbrpf32le,zscale=p=bt709,tonemap=tonemap=hable:desat=0,zscale=t=bt709:m=bt709:r=tv"
                args += listOf("-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709")
            }
            filters += "scale=${plan.width}:${plan.height}:flags=lanczos"
            filters += "setsar=1"
            args += listOf("-vf", filters.joinToString(","), "-pix_fmt", settings.videoCodec.pixelFormat)
            settings.videoCodec.profile?.let { args += listOf("-profile:v", it) }
            val threads = 4
            args += listOf("-threads", "$threads", "-filter_threads", "2")
            when (videoEncoder) {
                "libx264" -> args += listOf("-preset", "veryfast")
                "libx265" -> args += listOf("-preset", "fast", "-x265-params", "pools=2:frame-threads=2:log-level=error")
                "libvpx-vp9" -> args += listOf("-deadline", "good", "-cpu-used", "5", "-row-mt", "1")
                "libaom-av1" -> args += listOf("-cpu-used", "8", "-row-mt", "1")
                "libsvtav1" -> args += listOf("-preset", "8")
                "mjpeg" -> args += listOf("-q:v", when (settings.preset) { Preset.COMPACT -> "7"; Preset.QUALITY -> "2"; else -> "4" })
            }
            if (settings.videoCodec.usesTargetBitrate) {
                args += listOf("-b:v", plan.videoBitrate.toString())
            }
            // Intraframe editing codecs and MPEG-2 need a fixed output rate.
            if (settings.videoCodec.isEditingCodec || settings.videoCodec == VideoCodec.MPEG2) {
                args += listOf("-r", outputFrameRate(job.source.frameRate, settings.videoCodec == VideoCodec.MPEG2))
            }
        }
        if (settings.removeAudio) args += "-an"
        else {
            args += listOf("-c:a", settings.audioCodec.encoder)
            if (settings.audioCodec != AudioCodec.COPY && !settings.audioCodec.lossless)
                args += listOf("-b:a", settings.audioCodec.bitrate.toString())
            when (settings.audioCodec) {
                AudioCodec.VORBIS -> args += listOf("-strict:a", "experimental", "-ac", "2", "-ar", "48000")
                AudioCodec.OPUS, AudioCodec.AC3, AudioCodec.MP2 -> args += listOf("-ar", "48000")
                AudioCodec.PCM -> args += listOf("-ar", "48000")
                else -> Unit
            }
        }
        if (settings.container == OutputContainer.MP4 || settings.container == OutputContainer.MOV) {
            args += listOf("-movflags", "+faststart")
            if (settings.videoCodec == VideoCodec.HEVC || settings.videoCodec == VideoCodec.HEVC_10) args += listOf("-tag:v", "hvc1")
        }
        args += listOf("-max_muxing_queue_size", "2048", "-f", settings.container.muxer, output)
        return args
    }

    fun probe(input: String) = listOf("-v", "error", "-protocol_whitelist", "file,pipe,crypto,data", "-probesize", "33554432", "-analyzeduration", "30000000", "-show_entries",
        "format=duration:stream=codec_type,codec_name,width,height,r_frame_rate,avg_frame_rate,bit_rate,color_transfer:stream_tags=rotate:stream_side_data=rotation",
        "-of", "json", input)

    fun outputFrameRate(source: Float, mpeg2: Boolean): String {
        val rate = source.takeIf { it.isFinite() }?.coerceIn(1f, 60f) ?: 30f
        val standard = listOf(23.976024f to "24000/1001", 24f to "24", 25f to "25", 29.97003f to "30000/1001",
            30f to "30", 50f to "50", 59.94006f to "60000/1001", 60f to "60")
        val nearest = standard.minBy { kotlin.math.abs(it.first - rate) }
        return if (mpeg2 || kotlin.math.abs(nearest.first - rate) < .01f) nearest.second else String.format(Locale.ROOT, "%.6f", rate)
    }

    fun encoderNames(output: String): Set<String> = output.lineSequence().mapNotNull {
        Regex("^\\s*[VAS][A-Z.]{5}\\s+(\\S+)").find(it)?.groupValues?.get(1)
    }.toSet()

    fun muxerNames(output: String): Set<String> = output.lineSequence().flatMap {
        Regex("^\\s*E\\s+(\\S+)").find(it)?.groupValues?.get(1)?.split(',').orEmpty().asSequence()
    }.toSet()
}
