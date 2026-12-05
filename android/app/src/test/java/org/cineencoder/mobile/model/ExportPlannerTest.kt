// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.model

import org.junit.Assert.*
import org.junit.Test

class ExportPlannerTest {
    private fun source(width: Int = 3840, height: Int = 2160, durationMs: Long = 60_000) =
        SourceVideo("content://test/video", "clip.mp4", 100_000_000, durationMs, width, height)

    @Test fun `landscape and portrait preserve aspect ratio and use even dimensions`() {
        val landscape = ExportPlanner.plan(source(), ExportSettings(resolution = Resolution.FULL_HD))
        assertEquals(1920, landscape.width)
        assertEquals(1080, landscape.height)
        val portrait = ExportPlanner.plan(source(2160, 3840), ExportSettings(resolution = Resolution.FULL_HD))
        assertEquals(1080, portrait.width)
        assertEquals(1920, portrait.height)
        val odd = ExportPlanner.plan(source(853, 481), ExportSettings())
        assertEquals(0, odd.width % 2)
        assertEquals(0, odd.height % 2)
    }

    @Test fun `small sources are never upscaled`() {
        val plan = ExportPlanner.plan(source(640, 360), ExportSettings())
        assertEquals(640, plan.width)
        assertEquals(360, plan.height)
    }

    @Test fun `target size reserves space for audio and container`() {
        val settings = ExportSettings(preset = Preset.TARGET_SIZE, targetSizeMb = 20)
        val plan = ExportPlanner.plan(source(), settings)
        assertTrue(plan.estimatedBytes <= 20L * 1024 * 1024)
        val silent = ExportPlanner.plan(source(), settings.copy(removeAudio = true))
        assertEquals(ExportPlanner.AUDIO_BITRATE, silent.videoBitrate - plan.videoBitrate)
    }

    @Test(expected = IllegalArgumentException::class)
    fun `unusable target size is rejected rather than silently exceeded`() {
        ExportPlanner.plan(source(durationMs = 60 * 60 * 1000), ExportSettings(preset = Preset.TARGET_SIZE, targetSizeMb = 5))
    }

    @Test(expected = IllegalArgumentException::class)
    fun `unknown duration cannot produce a bogus bitrate`() {
        ExportPlanner.plan(source(durationMs = 0), ExportSettings())
    }

    @Test fun `quality presets produce increasing bitrates`() {
        val compact = ExportPlanner.plan(source(), ExportSettings(preset = Preset.COMPACT))
        val balanced = ExportPlanner.plan(source(), ExportSettings())
        val quality = ExportPlanner.plan(source(), ExportSettings(preset = Preset.QUALITY))
        assertTrue(compact.videoBitrate < balanced.videoBitrate)
        assertTrue(balanced.videoBitrate < quality.videoBitrate)
    }
}
