// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.model

enum class OutputContainer(val title: String, val extension: String, val muxer: String, val mime: String) {
    MP4("MP4", "mp4", "mp4", "video/mp4"),
    MATROSKA("Matroska · MKV", "mkv", "matroska", "video/x-matroska"),
    MOV("QuickTime · MOV", "mov", "mov", "video/quicktime"),
    WEBM("WebM", "webm", "webm", "video/webm"),
    AVI("AVI", "avi", "avi", "video/x-msvideo"),
    MPEG_TS("MPEG-TS", "ts", "mpegts", "video/mp2t"),
    MPEG_PS("MPEG-PS", "mpg", "mpeg", "video/mpeg"),
}

enum class VideoCodec(val title: String, val encoder: String, val pixelFormat: String = "yuv420p", val profile: String? = null) {
    H264("H.264 / AVC", "libx264"),
    HEVC("H.265 / HEVC", "libx265"),
    HEVC_10("H.265 / HEVC · 10 bit", "libx265", "yuv420p10le", "main10"),
    VP9("VP9", "libvpx-vp9"),
    AV1("AV1", "libaom-av1"),
    MPEG2("MPEG-2", "mpeg2video"),
    PRORES_PROXY("ProRes Proxy", "prores_ks", "yuv422p10le", "0"),
    PRORES_LT("ProRes LT", "prores_ks", "yuv422p10le", "1"),
    PRORES("ProRes 422", "prores_ks", "yuv422p10le", "2"),
    PRORES_HQ("ProRes 422 HQ", "prores_ks", "yuv422p10le", "3"),
    DNXHR_LB("DNxHR LB", "dnxhd", "yuv422p", "dnxhr_lb"),
    DNXHR_SQ("DNxHR SQ", "dnxhd", "yuv422p", "dnxhr_sq"),
    DNXHR_HQ("DNxHR HQ", "dnxhd", "yuv422p", "dnxhr_hq"),
    DNXHR_HQX("DNxHR HQX · 10 bit", "dnxhd", "yuv422p10le", "dnxhr_hqx"),
    MJPEG("Motion JPEG", "mjpeg", "yuvj422p"),
    COPY("COPY", "copy");

    val isEditingCodec get() = encoder == "prores_ks" || encoder == "dnxhd"
    val usesTargetBitrate get() = !isEditingCodec && this != COPY && this != MJPEG
}

enum class AudioCodec(val title: String, val encoder: String, val bitrate: Int) {
    AAC("AAC", "aac", 128_000),
    OPUS("Opus", "libopus", 128_000),
    VORBIS("Vorbis", "vorbis", 160_000),
    MP3("MP3", "libmp3lame", 192_000),
    AC3("AC-3", "ac3", 384_000),
    MP2("MP2", "mp2", 192_000),
    FLAC("FLAC", "flac", 768_000),
    ALAC("Apple Lossless", "alac", 768_000),
    PCM("PCM · 16 bit", "pcm_s16le", 1_536_000),
    COPY("COPY", "copy", 0);

    val lossless get() = this == FLAC || this == ALAC || this == PCM
}

enum class EncodingEngine { AUTO, SYSTEM, SOFTWARE }

class TargetSizeException(val minimumSizeMb: Int) : IllegalArgumentException("Target is too small for this duration")

data class FormatCapabilities(
    val softwareAvailable: Boolean = false,
    val encoders: Set<String> = emptySet(),
    val muxers: Set<String> = emptySet(),
    val systemVideo: Set<VideoCodec> = setOf(VideoCodec.H264),
)

object FormatCatalog {
    fun videoCodecs(container: OutputContainer): List<VideoCodec> = when (container) {
        OutputContainer.MP4 -> listOf(VideoCodec.H264, VideoCodec.HEVC, VideoCodec.HEVC_10, VideoCodec.AV1)
        OutputContainer.MATROSKA -> VideoCodec.entries.filter { it != VideoCodec.COPY }
        OutputContainer.MOV -> VideoCodec.entries.filter { it != VideoCodec.VP9 && it != VideoCodec.AV1 && it != VideoCodec.COPY }
        OutputContainer.WEBM -> listOf(VideoCodec.VP9, VideoCodec.AV1)
        OutputContainer.AVI -> listOf(VideoCodec.H264, VideoCodec.MPEG2, VideoCodec.MJPEG)
        OutputContainer.MPEG_TS -> listOf(VideoCodec.H264, VideoCodec.HEVC, VideoCodec.HEVC_10, VideoCodec.MPEG2)
        OutputContainer.MPEG_PS -> listOf(VideoCodec.MPEG2)
    } + VideoCodec.COPY

    fun audioCodecs(container: OutputContainer): List<AudioCodec> = when (container) {
        OutputContainer.MP4 -> listOf(AudioCodec.AAC, AudioCodec.MP3, AudioCodec.AC3)
        OutputContainer.MATROSKA -> AudioCodec.entries.filter { it != AudioCodec.COPY }
        OutputContainer.MOV -> listOf(AudioCodec.AAC, AudioCodec.PCM, AudioCodec.ALAC, AudioCodec.MP3, AudioCodec.AC3)
        OutputContainer.WEBM -> listOf(AudioCodec.OPUS, AudioCodec.VORBIS)
        OutputContainer.AVI -> listOf(AudioCodec.PCM, AudioCodec.MP3, AudioCodec.AC3)
        OutputContainer.MPEG_TS -> listOf(AudioCodec.AAC, AudioCodec.AC3, AudioCodec.MP2)
        OutputContainer.MPEG_PS -> listOf(AudioCodec.MP2, AudioCodec.AC3)
    } + AudioCodec.COPY

    fun normalize(settings: ExportSettings): ExportSettings {
        val video = settings.videoCodec.takeIf { it in videoCodecs(settings.container) } ?: videoCodecs(settings.container).first()
        val audio = settings.audioCodec.takeIf { it in audioCodecs(settings.container) } ?: audioCodecs(settings.container).first()
        return settings.copy(videoCodec = video, audioCodec = audio,
            preset = if (!video.usesTargetBitrate && settings.preset == Preset.TARGET_SIZE) Preset.BALANCED else settings.preset,
            resolution = if (video == VideoCodec.COPY) Resolution.ORIGINAL else settings.resolution,
            engine = if (settings.engine == EncodingEngine.SYSTEM && (settings.container != OutputContainer.MP4 ||
                video !in listOf(VideoCodec.H264, VideoCodec.HEVC) || (!settings.removeAudio && audio != AudioCodec.AAC))) EncodingEngine.AUTO else settings.engine)
    }

    fun settingsForContainer(settings: ExportSettings, caps: FormatCapabilities): ExportSettings {
        val preferred = normalize(settings)
        if (available(preferred, caps)) return preferred

        val videoOptions = listOf(preferred.videoCodec) + videoCodecs(settings.container).filter { it != VideoCodec.COPY }
        val audioOptions = listOf(preferred.audioCodec) + audioCodecs(settings.container).filter { it != AudioCodec.COPY }
        for (video in videoOptions.distinct()) {
            for (audio in audioOptions.distinct()) {
                val candidate = normalize(settings.copy(videoCodec = video, audioCodec = audio))
                if (available(candidate, caps)) return candidate
            }
        }
        return preferred
    }

    fun canUseSystem(settings: ExportSettings, caps: FormatCapabilities): Boolean =
        settings.container == OutputContainer.MP4 && settings.videoCodec in caps.systemVideo &&
            settings.videoCodec in listOf(VideoCodec.H264, VideoCodec.HEVC) &&
            (settings.removeAudio || settings.audioCodec == AudioCodec.AAC)

    fun usesSystem(settings: ExportSettings, caps: FormatCapabilities): Boolean =
        settings.engine != EncodingEngine.SOFTWARE && canUseSystem(settings, caps)

    fun available(settings: ExportSettings, caps: FormatCapabilities): Boolean {
        if (settings.videoCodec !in videoCodecs(settings.container) || (!settings.removeAudio && settings.audioCodec !in audioCodecs(settings.container))) return false
        if (settings.engine == EncodingEngine.SYSTEM) return canUseSystem(settings, caps)
        if (settings.engine == EncodingEngine.AUTO && canUseSystem(settings, caps)) return true
        return caps.softwareAvailable && settings.container.muxer in caps.muxers &&
            (settings.videoCodec == VideoCodec.COPY || settings.videoCodec.encoder in caps.encoders) &&
            (settings.removeAudio || settings.audioCodec == AudioCodec.COPY || settings.audioCodec.encoder in caps.encoders)
    }

    fun summary(settings: ExportSettings): String = "${settings.container.extension.uppercase()} · ${settings.videoCodec.title}" +
        if (settings.removeAudio) "" else " · ${settings.audioCodec.title}"

    fun copyCompatible(settings: ExportSettings, source: SourceVideo): Boolean {
        val video = source.videoCodec
        val audio = source.audioCodec
        if (settings.videoCodec == VideoCodec.COPY && video != null) {
            val allowed = when (settings.container) {
                OutputContainer.WEBM -> setOf("vp8", "vp9", "av1")
                OutputContainer.MPEG_TS -> setOf("h264", "hevc", "mpeg2video", "mpeg1video")
                OutputContainer.MPEG_PS -> setOf("mpeg1video", "mpeg2video")
                else -> null
            }
            if (allowed != null && video !in allowed) return false
        }
        if (!settings.removeAudio && settings.audioCodec == AudioCodec.COPY && audio != null &&
            settings.container == OutputContainer.WEBM && audio !in setOf("opus", "vorbis")) return false
        return true
    }
}
