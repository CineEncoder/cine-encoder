// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.data

import android.app.Application
import androidx.test.core.app.ApplicationProvider
import org.cineencoder.mobile.model.*
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], application = Application::class)
class StudioStoreTest {
    @Test fun oldQueueRetainsItsVideosAndDefaultsToMp4() {
        val context = ApplicationProvider.getApplicationContext<Application>()
        val oldSettings = JSONObject().put("preset", "BALANCED").put("resolution", "FULL_HD").put("target", 25).put("mute", false)
        val old = JSONObject().put("version", 1).put("settings", oldSettings).put("jobs", JSONArray().put(JSONObject()
            .put("id", "existing").put("source", JSONObject().put("uri", "content://existing").put("name", "holiday.mp4")
                .put("size", 1000).put("duration", 1000).put("width", 640).put("height", 360))
            .put("settings", oldSettings).put("status", "COMPLETED").put("output", "content://finished").put("error", JSONObject.NULL).put("created", 1)))
        File(context.filesDir, "studio.json").writeText(old.toString())
        val loaded = StudioStore(context).read()
        assertEquals("content://finished", loaded.jobs.single().outputUri)
        assertEquals(OutputContainer.MP4, loaded.settings.container)
        assertEquals(VideoCodec.H264, loaded.settings.videoCodec)
        assertEquals(AudioCodec.AAC, loaded.settings.audioCodec)
        assertFalse(loaded.isPaused)
    }

    @Test fun newProfilesSurviveRestartWithTheirSelectedContainer() {
        val context = ApplicationProvider.getApplicationContext<Application>()
        val settings = ExportSettings(resolution = Resolution.FULL_HD, container = OutputContainer.MOV, videoCodec = VideoCodec.PRORES_HQ,
            audioCodec = AudioCodec.PCM, engine = EncodingEngine.SOFTWARE)
        val state = StudioState(settings, listOf(ExportJob("new", SourceVideo("content://source", "source.mkv", 1000, 1000, 640, 360), settings)))
        val store = StudioStore(context)
        store.write(state.copy(isPaused = true))
        val loaded = store.read()
        assertEquals(settings, loaded.settings)
        assertEquals(settings, loaded.jobs.single().settings)
        assertTrue(loaded.isPaused)
    }
}
