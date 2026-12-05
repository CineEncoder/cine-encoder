// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import org.cineencoder.mobile.model.*
import org.junit.Assert.*
import org.junit.Test
import org.junit.rules.TemporaryFolder
import org.junit.Rule
import java.io.File
import java.util.concurrent.TimeUnit

/** Runs real FFmpeg encoders/muxers using the same pinned distribution as Android. */
class FfmpegFormatsTest {
    @get:Rule val temporary = TemporaryFolder()
    private val directory = File(checkNotNull(System.getProperty("cine.ffmpeg.dir")))
    private val suffix = if (System.getProperty("os.name").orEmpty().startsWith("Windows")) ".exe" else ""

    private fun run(arguments: List<String>, probe: Boolean = false): String {
        val binary = File(directory, (if (probe) "ffprobe" else "ffmpeg") + suffix)
        assertTrue("Missing host FFmpeg binary: $binary", binary.isFile)
        val log = File.createTempFile("ffmpeg-test-", ".log", temporary.root)
        val builder = ProcessBuilder(listOf(binary.absolutePath) + arguments).redirectErrorStream(true).redirectOutput(log)
        builder.environment()["LD_LIBRARY_PATH"] = directory.absolutePath
        val process = builder.start()
        if (!process.waitFor(60, TimeUnit.SECONDS)) { process.destroyForcibly(); fail("FFmpeg timed out") }
        val text = log.readText()
        assertEquals(text, 0, process.exitValue())
        return text
    }

    @Test fun `exports real streams in every container and editing codecs`() {
        val input = File(temporary.root, "source 'тест' 01.mp4")
        run(listOf("-v", "error", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=25", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000",
            "-t", "1", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt", "yuv420p", "-c:a", "aac", "-ac", "2", input.absolutePath))
        val source = SourceVideo("content://test/source", input.name, input.length(), 1000, 320, 180, 25f, "h264", "aac")
        data class Case(val container: OutputContainer, val video: VideoCodec, val audio: AudioCodec, val expectedVideo: String, val expectedAudio: String)
        val cases = listOf(
            Case(OutputContainer.MP4, VideoCodec.H264, AudioCodec.AAC, "h264", "aac"),
            Case(OutputContainer.MP4, VideoCodec.HEVC_10, AudioCodec.AAC, "hevc", "aac"),
            Case(OutputContainer.MATROSKA, VideoCodec.HEVC, AudioCodec.FLAC, "hevc", "flac"),
            Case(OutputContainer.MOV, VideoCodec.PRORES_HQ, AudioCodec.PCM, "prores", "pcm_s16le"),
            Case(OutputContainer.MOV, VideoCodec.DNXHR_HQX, AudioCodec.PCM, "dnxhd", "pcm_s16le"),
            Case(OutputContainer.WEBM, VideoCodec.VP9, AudioCodec.OPUS, "vp9", "opus"),
            Case(OutputContainer.WEBM, VideoCodec.AV1, AudioCodec.OPUS, "av1", "opus"),
            Case(OutputContainer.AVI, VideoCodec.MJPEG, AudioCodec.PCM, "mjpeg", "pcm_s16le"),
            Case(OutputContainer.MPEG_TS, VideoCodec.H264, AudioCodec.AAC, "h264", "aac"),
            Case(OutputContainer.MPEG_PS, VideoCodec.MPEG2, AudioCodec.MP2, "mpeg2video", "mp2"),
            Case(OutputContainer.MATROSKA, VideoCodec.COPY, AudioCodec.COPY, "h264", "aac"),
        )
        for ((index, case) in cases.withIndex()) {
            val output = File(temporary.root, "output-$index.${case.container.extension}")
            val settings = FormatCatalog.normalize(ExportSettings(container = case.container, videoCodec = case.video,
                audioCodec = case.audio, resolution = Resolution.ORIGINAL, engine = EncodingEngine.SOFTWARE))
            val job = ExportJob("case-$index", source, settings)
            run(FfmpegCommands.export(job, input.absolutePath, output.absolutePath))
            assertTrue("Empty output: $case", output.length() > 0)
            val streams = run(listOf("-v", "error", "-show_entries", "stream=codec_name,width,height,pix_fmt:format=duration", "-of", "default", output.absolutePath), probe = true)
            assertTrue("$case\n$streams", streams.contains("codec_name=${case.expectedVideo}"))
            assertTrue("$case\n$streams", streams.contains("codec_name=${case.expectedAudio}"))
            assertTrue("$case\n$streams", streams.contains("width=320") && streams.contains("height=180"))
            if (case.video == VideoCodec.HEVC_10 || case.video == VideoCodec.DNXHR_HQX) assertTrue(streams, streams.contains("10le"))
            // Decode the resulting streams, rather than accepting a renamed or empty file.
            run(listOf("-v", "error", "-i", output.absolutePath, "-f", "null", "-"))
            if (case.video == VideoCodec.COPY) {
                fun hash(file: File) = run(listOf("-v", "error", "-i", file.absolutePath, "-map", "0:v:0", "-c", "copy", "-f", "hash", "-hash", "sha256", "-")).trim()
                assertEquals("Remuxing must retain the compressed video packets", hash(input), hash(output))
            }
        }
    }

    @Test fun `capability parser sees encoders and muxers shipped in the distribution`() {
        val encoders = FfmpegCommands.encoderNames(run(listOf("-hide_banner", "-encoders")))
        assertTrue(encoders.toString(), encoders.containsAll(listOf("libx264", "libx265", "libvpx-vp9", "libaom-av1", "prores_ks", "dnxhd", "aac", "libopus")))
        val muxers = FfmpegCommands.muxerNames(run(listOf("-hide_banner", "-muxers")))
        assertTrue(muxers.toString(), muxers.containsAll(OutputContainer.entries.map { it.muxer }))
    }

    @Test fun `HDR input is tone mapped to BT709 before ProRes export`() {
        val input = File(temporary.root, "hdr.mkv")
        run(listOf("-v", "error", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=25", "-t", "1",
            "-pix_fmt", "yuv420p10le", "-color_primaries", "bt2020", "-color_trc", "smpte2084", "-colorspace", "bt2020nc",
            "-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "pools=1:frame-threads=1:log-level=error:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc", input.absolutePath))
        val source = SourceVideo("content://test/hdr", input.name, input.length(), 1000, 320, 180, 25f,
            videoCodec = "hevc", colorTransfer = "smpte2084")
        val settings = ExportSettings(container = OutputContainer.MOV, videoCodec = VideoCodec.PRORES_HQ,
            removeAudio = true, engine = EncodingEngine.SOFTWARE)
        val output = File(temporary.root, "sdr.mov")
        run(FfmpegCommands.export(ExportJob("hdr", source, settings), input.absolutePath, output.absolutePath))
        val metadata = run(listOf("-v", "error", "-show_entries", "stream=color_transfer,color_primaries,color_space,pix_fmt",
            "-of", "default", output.absolutePath), probe = true)
        assertTrue(metadata, metadata.contains("color_transfer=bt709"))
        assertTrue(metadata, metadata.contains("color_primaries=bt709"))
        assertTrue(metadata, metadata.contains("pix_fmt=yuv422p10le"))
        run(listOf("-v", "error", "-i", output.absolutePath, "-f", "null", "-"))
    }
}
