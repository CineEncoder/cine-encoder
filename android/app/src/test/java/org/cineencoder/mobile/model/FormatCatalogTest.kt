// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.model

import org.junit.Assert.*
import org.junit.Test
import org.cineencoder.mobile.export.FfmpegCommands

class FormatCatalogTest {
    @Test fun `MPEG2 uses an exact supported rate instead of a rounded decimal`() {
        assertEquals("30000/1001", FfmpegCommands.outputFrameRate(29.97003f, true))
        assertEquals("25", FfmpegCommands.outputFrameRate(27f, true))
    }
    @Test fun `changing to WebM replaces incompatible H264 AAC settings`() {
        val changed = FormatCatalog.normalize(ExportSettings(container = OutputContainer.WEBM))
        assertEquals(VideoCodec.VP9, changed.videoCodec)
        assertEquals(AudioCodec.OPUS, changed.audioCodec)
        assertFalse(VideoCodec.PRORES in FormatCatalog.videoCodecs(OutputContainer.MP4))
        assertFalse(AudioCodec.AAC in FormatCatalog.audioCodecs(OutputContainer.WEBM))
    }

    @Test fun `copy bypasses scaling and target size controls`() {
        val settings = FormatCatalog.normalize(ExportSettings(videoCodec = VideoCodec.COPY, preset = Preset.TARGET_SIZE))
        assertEquals(Resolution.ORIGINAL, settings.resolution)
        assertEquals(Preset.BALANCED, settings.preset)
        val source = SourceVideo("content://test", "clip.mp4", 10000, 1000, 853, 481)
        val plan = ExportPlanner.plan(source, settings)
        assertEquals(853, plan.width)
        assertEquals(481, plan.height)
        assertEquals(10000L, plan.estimatedBytes)
    }

    @Test fun `an absent FFmpeg engine cannot be selected for unsupported formats`() {
        val capabilities = FormatCapabilities()
        assertTrue(FormatCatalog.available(ExportSettings(), capabilities))
        assertFalse(FormatCatalog.available(ExportSettings(engine = EncodingEngine.SOFTWARE), capabilities))
        assertFalse(FormatCatalog.available(FormatCatalog.normalize(ExportSettings(container = OutputContainer.MOV)), capabilities))
    }

    @Test fun `system codecs never silently replace a selected software codec`() {
        val caps = FormatCapabilities(systemVideo = setOf(VideoCodec.H264, VideoCodec.HEVC))
        assertTrue(FormatCatalog.usesSystem(ExportSettings(videoCodec = VideoCodec.HEVC), caps))
        assertFalse(FormatCatalog.usesSystem(ExportSettings(videoCodec = VideoCodec.HEVC_10), caps))
        assertFalse(FormatCatalog.usesSystem(ExportSettings(engine = EncodingEngine.SOFTWARE), caps))
    }

    @Test fun `a known incompatible source cannot be copied to WebM`() {
        val source = SourceVideo("content://test", "clip.mp4", 100, 1000, 640, 360, videoCodec = "h264", audioCodec = "aac")
        val settings = FormatCatalog.normalize(ExportSettings(container = OutputContainer.WEBM, videoCodec = VideoCodec.COPY))
        assertFalse(FormatCatalog.copyCompatible(settings, source))
        assertTrue(FormatCatalog.copyCompatible(settings.copy(videoCodec = VideoCodec.VP9), source))
    }

    @Test fun `editing profiles do not advertise a size estimate`() {
        val settings = FormatCatalog.normalize(ExportSettings(container = OutputContainer.MOV, videoCodec = VideoCodec.PRORES_HQ, preset = Preset.TARGET_SIZE))
        assertEquals(Preset.BALANCED, settings.preset)
        assertEquals(0L, ExportPlanner.plan(SourceVideo("content://test", "clip.mov", 100, 1000, 640, 360), settings).estimatedBytes)
    }
}
