// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile

import android.app.Application
import android.graphics.Bitmap
import android.graphics.Canvas
import androidx.activity.ComponentActivity
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.test.platform.app.InstrumentationRegistry
import org.cineencoder.mobile.model.*
import org.cineencoder.mobile.ui.CineApp
import org.cineencoder.mobile.ui.CineTheme
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode
import org.robolectric.shadows.ShadowDialog
import java.io.File
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.runtime.mutableStateOf

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "en-rUS-w393dp-h852dp-xhdpi", application = Application::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
class StudioUiTest {
    @get:Rule val compose = createAndroidComposeRule<ComponentActivity>()
    private val context = InstrumentationRegistry.getInstrumentation().targetContext

    @Test fun choosingVideosInvokesPickerWithoutStartingAnExport() {
        var imported = false
        var exported = false
        compose.setContent { CineTheme { CineApp(StudioState(), { imported = true }, {}, { exported = true }, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        compose.onNodeWithText(context.getString(R.string.add_videos)).performClick()
        assertTrue(imported)
        assertFalse(exported)
    }

    @Test fun chooseMovProresAndPcmAndRenderExtendedSettings() {
        val capabilities = FormatCapabilities(true, VideoCodec.entries.map { it.encoder }.toSet() + AudioCodec.entries.map { it.encoder },
            OutputContainer.entries.map { it.muxer }.toSet(), setOf(VideoCodec.H264, VideoCodec.HEVC))
        var state by mutableStateOf(StudioState(capabilities = capabilities))
        compose.setContent { CineTheme { CineApp(state, {}, { state = state.copy(settings = FormatCatalog.normalize(it)) }, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        compose.onAllNodesWithContentDescription(context.getString(R.string.settings))[0].performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.container)).performClick()
        compose.onNodeWithText(OutputContainer.MOV.title).performScrollTo().performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.video_codec)).performScrollTo().performClick()
        compose.onNodeWithText(VideoCodec.PRORES_HQ.title).performScrollTo().performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.audio_codec)).performScrollTo().performClick()
        compose.onNodeWithText(AudioCodec.PCM.title).performScrollTo().performClick()
        assertEquals(OutputContainer.MOV, state.settings.container)
        assertEquals(VideoCodec.PRORES_HQ, state.settings.videoCodec)
        assertEquals(AudioCodec.PCM, state.settings.audioCodec)
        compose.onNodeWithText(context.getString(R.string.settings_description)).performScrollTo()
        compose.onNodeWithText(context.getString(R.string.done)).assertIsDisplayed()
        capture(if (context.resources.configuration.locales[0].language == "ru") "formats-prores-ru" else "formats-prores-en")
    }

    @Test @Config(qualifiers = "ru-rRU-w393dp-h852dp-xhdpi") fun editingFormatsWorkInRussian() {
        chooseMovProresAndPcmAndRenderExtendedSettings()
    }

    @Test fun changingContainerExplainsAutomaticCodecChanges() {
        val capabilities = FormatCapabilities(true, setOf(VideoCodec.AV1.encoder, AudioCodec.VORBIS.encoder),
            setOf(OutputContainer.WEBM.muxer))
        var state by mutableStateOf(StudioState(capabilities = capabilities))
        compose.setContent {
            CineTheme {
                CineApp(state, {}, { state = state.copy(settings = it) }, {}, {}, {}, {}, {}, {}, {}, { _, _ -> })
            }
        }
        compose.onAllNodesWithContentDescription(context.getString(R.string.settings)).onFirst().performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.container)).performClick()
        compose.onNodeWithText(OutputContainer.WEBM.title).performScrollTo().performClick()
        compose.onNodeWithText(context.getString(R.string.container_settings_adjusted)).performScrollTo().assertIsDisplayed()
        assertEquals(OutputContainer.WEBM, state.settings.container)
        assertEquals(VideoCodec.AV1, state.settings.videoCodec)
        assertEquals(AudioCodec.VORBIS, state.settings.audioCodec)
    }

    @Test fun retryingFailedVideoIsExplicitAndShowsItsError() {
        var retried: String? = null
        val job = ExportJob("failed", SourceVideo("content://test", "broken.mp4", 1000, 1000, 640, 360), ExportSettings(),
            status = JobStatus.FAILED, error = "Test codec error")
        compose.setContent { CineTheme { CineApp(StudioState(jobs = listOf(job)), {}, {}, {}, {}, {}, {}, { retried = it }, {}, {}, { _, _ -> }) } }
        compose.onNodeWithText(context.getString(R.string.queue)).performClick()
        compose.onNodeWithText("Test codec error").assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.retry)).performClick()
        assertEquals("failed", retried)
    }

    @Test fun tappingAudioLabelTogglesAudioRemoval() {
        var state by mutableStateOf(StudioState())
        compose.setContent {
            CineTheme {
                CineApp(state, {}, { state = state.copy(settings = it) }, {}, {}, {}, {}, {}, {}, {}, { _, _ -> })
            }
        }
        compose.onAllNodesWithContentDescription(context.getString(R.string.settings))[0].performClick()
        val removeAudio = compose.onNodeWithText(context.getString(R.string.remove_audio)).performScrollTo()
        val audioCodec = compose.onNodeWithContentDescription(context.getString(R.string.audio_codec))
        audioCodec.assertExists()
        removeAudio.assertIsOff().performClick().assertIsOn()
        audioCodec.assertDoesNotExist()
        removeAudio.performClick().assertIsOff()
        audioCodec.assertExists()
        assertEquals(AudioCodec.AAC, state.settings.audioCodec)
    }

    @Test @Config(qualifiers = "ru-rRU-w320dp-h680dp-xhdpi")
    fun resolutionCanBeSelectedOnANarrowScreenWithLargeText() {
        checkResolutionWithLargeText("settings-compact-large-text-ru")
    }

    @Test @Config(qualifiers = "ru-rRU-w680dp-h320dp-land-xhdpi")
    fun resolutionCanBeSelectedInLandscapeWithLargeText() {
        checkResolutionWithLargeText("settings-landscape-large-text-ru")
    }

    private fun checkResolutionWithLargeText(screenshot: String) {
        var state by mutableStateOf(StudioState())
        compose.setContent {
            val density = androidx.compose.ui.platform.LocalDensity.current
            androidx.compose.runtime.CompositionLocalProvider(
                androidx.compose.ui.platform.LocalDensity provides androidx.compose.ui.unit.Density(density.density, 1.7f),
            ) {
                CineTheme {
                    CineApp(state, {}, { state = state.copy(settings = it) }, {}, {}, {}, {}, {}, {}, {}, { _, _ -> })
                }
            }
        }
        compose.onNodeWithContentDescription(context.getString(R.string.settings)).assertIsDisplayed().performClick()
        val done = compose.onNodeWithText(context.getString(R.string.done)).assertIsDisplayed()
        val headerBounds = done.getUnclippedBoundsInRoot()
        compose.onNodeWithText(context.getString(R.string.original)).performScrollTo().assertIsSelected()
        compose.onNodeWithText("720p").performScrollTo().assertIsDisplayed().performTouchInput { click() }
        assertEquals(Resolution.HD, state.settings.resolution)
        assertEquals(headerBounds, done.assertIsDisplayed().getUnclippedBoundsInRoot())
        capture(screenshot)
        done.performClick()
        compose.onNodeWithText(context.getString(R.string.done)).assertDoesNotExist()
    }

    @Test fun exportSettingsReopenAfterStateRestoration() {
        val restoration = androidx.compose.ui.test.junit4.StateRestorationTester(compose)
        restoration.setContent {
            CineTheme { CineApp(StudioState(), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) }
        }
        compose.onAllNodesWithContentDescription(context.getString(R.string.settings)).onFirst().performClick()
        val description = context.getString(R.string.settings_description)
        compose.onNodeWithText(description).assertIsDisplayed()
        restoration.emulateSavedInstanceStateRestore()
        compose.onNodeWithText(description).assertIsDisplayed()
    }

    @Test @Config(qualifiers = "ru-rRU-w393dp-h852dp-xhdpi")
    fun removingCompletedExportFromLibraryRemovesItsCard() {
        val source = SourceVideo("content://test/source", "source.mp4", 5L * 1024 * 1024 / 2, 1000, 640, 360)
        val job = ExportJob("result", source, ExportSettings(), status = JobStatus.COMPLETED,
            outputUri = "content://test/result", outputSize = 750L * 1024)
        var state by mutableStateOf(StudioState(jobs = listOf(job)))
        compose.setContent {
            CineTheme {
                CineApp(state, {}, {}, {}, {}, {}, { id ->
                    state = state.copy(jobs = state.jobs.filterNot { it.id == id })
                }, {}, {}, {}, { _, _ -> })
            }
        }
        compose.onNodeWithText(context.getString(R.string.library)).performClick()
        compose.onNodeWithText(context.getString(R.string.size_change, "2,5 МБ", "750 КБ")).assertIsDisplayed()
        compose.onNodeWithContentDescription(context.getString(R.string.remove_from_library)).performClick()
        compose.onNodeWithText(context.getString(R.string.library_empty_title)).assertIsDisplayed()
    }

    @Test fun clearingLibraryRequiresConfirmation() {
        val job = ExportJob("result", SourceVideo("content://test/source", "source.mp4", 1000, 1000, 640, 360),
            ExportSettings(), status = JobStatus.COMPLETED, outputUri = "content://test/result")
        var state by mutableStateOf(StudioState(jobs = listOf(job)))
        val clearLabel = context.getString(R.string.clear_library)
        compose.setContent {
            CineTheme {
                CineApp(state, {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> },
                    onClearLibrary = { state = state.copy(jobs = emptyList()) })
            }
        }
        compose.onNodeWithText(context.getString(R.string.library)).performClick()
        compose.onNodeWithText(clearLabel).performClick()
        compose.onNodeWithText(context.getString(R.string.clear_library_description)).assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.cancel)).performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.remove_from_library)).assertIsDisplayed()
        compose.onNodeWithText(clearLabel).performClick()
        compose.onNode(hasText(clearLabel) and hasClickAction() and hasAnyAncestor(isDialog())).performClick()
        compose.onNodeWithText(context.getString(R.string.library_empty_title)).assertIsDisplayed()
    }

    @Test fun clearingQueueRequiresConfirmationForPendingJobs() {
        val job = ExportJob("pending", SourceVideo("content://test/source", "pending.mp4", 1000, 1000, 640, 360),
            ExportSettings())
        var state by mutableStateOf(StudioState(jobs = List(25) { job.copy(id = "pending-$it") }))
        compose.setContent {
            CineTheme {
                CineApp(state, {}, {}, {}, {}, {}, {}, {}, { state = state.copy(jobs = state.completed) },
                    {}, { _, _ -> })
            }
        }
        compose.onAllNodes(hasText(context.getString(R.string.queue)) and hasClickAction()).onLast().performClick()
        val label = context.getString(R.string.clear_queue)
        compose.onNodeWithText(label).assertIsDisplayed().performClick()
        compose.onNodeWithText(context.getString(R.string.clear_queue_description)).assertIsDisplayed()
        compose.onNode(hasText(label) and hasClickAction() and hasAnyAncestor(isDialog())).performClick()
        compose.onNodeWithText(context.getString(R.string.queue_empty_title)).assertIsDisplayed()
    }

    @Test @Config(qualifiers = "ru-rRU-w360dp-h640dp-xhdpi")
    fun fourPresetsAreVisibleOnTheStudioStartScreen() {
        compose.setContent { CineTheme { CineApp(StudioState(), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        val presetLabels = listOf(
            R.string.preset_balanced, R.string.preset_balanced_description,
            R.string.preset_compact, R.string.preset_compact_description,
            R.string.preset_quality, R.string.preset_quality_description,
            R.string.preset_target, R.string.preset_target_description,
        )
        val navigationTop = compose.onNode(hasText(context.getString(R.string.queue)) and hasClickAction())
            .getUnclippedBoundsInRoot().top
        presetLabels.forEach { label ->
            val text = compose.onNodeWithText(context.getString(label)).assertIsDisplayed()
            assertTrue(context.getString(label), text.getUnclippedBoundsInRoot().bottom <= navigationTop)
        }
        capture("studio-compact-ru")
    }

    @Test fun renderStudioAndSettings() {
        compose.setContent { CineTheme { CineApp(StudioState(), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        compose.onNodeWithText("MOBILE").assertIsDisplayed()
        capture("studio-en")
        compose.onAllNodesWithContentDescription(context.getString(R.string.settings))[0].performClick()
        compose.onNodeWithText(context.getString(R.string.settings_description)).assertIsDisplayed()
        capture("settings-en")
    }

    @Test @Config(qualifiers = "ru-rRU-w393dp-h852dp-xhdpi") fun renderRussianStudio() {
        compose.setContent { CineTheme { CineApp(StudioState(), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        compose.onNodeWithText(context.getString(R.string.add_videos)).assertIsDisplayed()
        capture("studio-ru")
        compose.onAllNodesWithContentDescription(context.getString(R.string.settings))[0].performClick()
        compose.onNodeWithText(context.getString(R.string.settings_description)).assertIsDisplayed()
        capture("settings-ru")
    }

    @Test fun activeQueueDistinguishesCancellingExportFromRemovingWaitingVideo() {
        val source = SourceVideo("content://test/video", "Mountain_walk.mp4", 80L * 1024 * 1024, 45_000, 1920, 1080)
        val running = ExportJob("running", source, ExportSettings(), status = JobStatus.RUNNING, progress = 38)
        val pending = ExportJob("waiting", source.copy(name = "Summer_evening.mp4"), ExportSettings())
        val cancelled = mutableListOf<String>()
        val removed = mutableListOf<String>()
        var queueStopped = false
        compose.setContent {
            CineTheme {
                CineApp(
                    state = StudioState(jobs = listOf(running, pending), isProcessing = true),
                    onAdd = {}, onSettings = {}, onStart = {}, onStop = { queueStopped = true },
                    onCancel = { cancelled.add(it) }, onRemove = { removed.add(it) },
                    onRetry = {}, onClear = {}, onDismissNotice = {}, onOpen = { _, _ -> },
                )
            }
        }
        compose.onAllNodes(hasText(context.getString(R.string.queue)) and hasClickAction()).onLast().performClick()
        compose.onAllNodesWithText("Mountain_walk.mp4")[0].assertIsDisplayed()
        capture("queue-en")
        compose.onNodeWithContentDescription(context.getString(R.string.cancel_current_export)).performClick()
        compose.onNodeWithContentDescription(context.getString(R.string.remove)).performScrollTo().performClick()
        assertEquals(listOf(running.id), cancelled)
        assertEquals(listOf(pending.id), removed)
        assertFalse(queueStopped)
    }

    @Test fun savingLastJobStillCountsInStudioQueue() {
        val source = SourceVideo("content://test/source", "source.mp4", 1000, 1000, 640, 360)
        val job = ExportJob("saving", source, ExportSettings(), status = JobStatus.SAVING, progress = 100)
        compose.setContent {
            CineTheme { CineApp(StudioState(jobs = listOf(job), isProcessing = true), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) }
        }
        val label = context.getString(R.string.queue_badge, 1)
        compose.onNode(hasScrollAction()).performScrollToNode(hasText(label))
        compose.onNodeWithText(label).assertIsDisplayed()
    }

    @Test fun showBlockedJobScrollsToItsCard() {
        val source = SourceVideo("content://test/source", "queued.mp4", 1000, 1000, 640, 360)
        val waiting = List(20) { ExportJob("waiting-$it", source, ExportSettings()) }
        val blocked = ExportJob("blocked", source.copy(name = "blocked.mp4"),
            ExportSettings(videoCodec = VideoCodec.AV1))
        compose.setContent {
            CineTheme {
                CineApp(StudioState(jobs = waiting + blocked), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> })
            }
        }
        compose.onNodeWithText(context.getString(R.string.edit_queue_settings)).performClick()
        compose.onNodeWithText(context.getString(R.string.settings_description)).assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.done)).assertIsDisplayed().performClick()
        compose.onNodeWithText(context.getString(R.string.show_blocking_job)).performClick()
        compose.onNodeWithText("blocked.mp4").assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.queue_job_blocked)).assertIsDisplayed().performClick()
        compose.onNodeWithText(context.getString(R.string.settings_description)).assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.done)).assertIsDisplayed().performClick()
        compose.onNodeWithText(context.getString(R.string.library)).performClick()
        compose.onNodeWithText(context.getString(R.string.library_empty_title)).assertIsDisplayed()
        compose.onAllNodes(hasText(context.getString(R.string.queue)) and hasClickAction()).onLast().performClick()
        compose.onNodeWithText("blocked.mp4").assertIsDisplayed()
    }

    @Test fun activeExportBarScrollsToTheRunningJob() {
        val source = SourceVideo("content://test/source", "waiting.mp4", 1000, 1000, 640, 360)
        val waiting = List(20) { ExportJob("waiting-$it", source, ExportSettings()) }
        val running = ExportJob("running", source.copy(name = "running.mp4"), ExportSettings(),
            status = JobStatus.RUNNING, progress = 0)
        compose.setContent {
            CineTheme {
                CineApp(StudioState(jobs = waiting + running + waiting.first().copy(id = "after"), isProcessing = true, isImporting = true), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> })
            }
        }
        compose.onNode(hasText(context.getString(R.string.preparing_export)) and hasClickAction()).assertIsDisplayed()
        compose.onNode(hasText("running.mp4") and hasClickAction()).performClick()
        compose.onNode(hasText("running.mp4") and !hasClickAction()).assertIsDisplayed()
    }

    @Test fun batchImportShowsProgressInStudioAndQueue() {
        val state = StudioState(isImporting = true, importTotal = 4, importChecked = 2)
        compose.setContent { CineTheme { CineApp(state, {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        val progress = context.getString(R.string.import_progress, 2, 4)
        compose.onNodeWithText(progress).assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.queue)).performClick()
        compose.onNodeWithText(progress).assertIsDisplayed()
    }

    @Test fun importNoticeCanOpenQueue() {
        val source = SourceVideo("content://test/source", "waiting.mp4", 1000, 1000, 640, 360)
        val waiting = List(20) { ExportJob("waiting-$it", source, ExportSettings()) }
        val imported = ExportJob("imported", source.copy(name = "imported.mp4"), ExportSettings())
        var state by mutableStateOf(StudioState(jobs = waiting))
        compose.setContent { CineTheme { CineApp(state, {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        compose.onAllNodes(hasText(context.getString(R.string.queue)) and hasClickAction()).onLast().performClick()
        compose.runOnIdle {
            state = state.copy(jobs = waiting + imported,
                notice = StudioNotice("Imported videos", importedJobId = imported.id))
        }
        compose.onNodeWithText(context.getString(R.string.show_imported_job)).performClick()
        compose.onNodeWithText("imported.mp4").assertIsDisplayed()
    }

    @Test fun pausedExportCanResumeFromTheBottomBar() {
        val source = SourceVideo("content://test/source", "source.mp4", 1000, 1000, 640, 360)
        val running = ExportJob("running", source, ExportSettings(), status = JobStatus.RUNNING)
        val next = running.copy(id = "next", status = JobStatus.PENDING)
        var state by mutableStateOf(StudioState(jobs = listOf(running, next), isProcessing = true))
        var resumed = false
        compose.setContent {
            CineTheme {
                CineApp(state, {}, {}, { resumed = true }, {}, {}, {}, {}, {}, {}, { _, _ -> },
                    onPause = { state = state.copy(isPaused = true) },
                    onCancelScheduledPause = { state = state.copy(isPaused = false) })
            }
        }
        compose.onNodeWithContentDescription(context.getString(R.string.pause_export)).performClick()
        compose.onNodeWithText(context.getString(R.string.pausing_export)).assertIsDisplayed()
        compose.onNodeWithContentDescription(context.getString(R.string.cancel_scheduled_pause)).performClick()
        compose.onNodeWithText(context.getString(R.string.pausing_export)).assertDoesNotExist()
        compose.onNodeWithContentDescription(context.getString(R.string.pause_export)).performClick()
        compose.runOnIdle {
            state = state.copy(jobs = listOf(running.copy(status = JobStatus.COMPLETED), next), isProcessing = false)
        }
        compose.onNodeWithText(context.getString(R.string.paused_export_description)).assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.resume_export)).performClick()
        assertTrue(resumed)
    }

    @Test fun incompatibleStreamCopyExplainsWhyQueueCannotStart() {
        val source = SourceVideo("content://test/source", "avc.mp4", 1000, 1000, 640, 360, videoCodec = "h264")
        val settings = ExportSettings(container = OutputContainer.WEBM, videoCodec = VideoCodec.COPY, removeAudio = true)
        val state = StudioState(jobs = listOf(ExportJob("copy", source, settings)),
            capabilities = FormatCapabilities(softwareAvailable = true, muxers = setOf(OutputContainer.WEBM.muxer)))
        compose.setContent { CineTheme { CineApp(state, {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) } }
        compose.onNodeWithText(context.getString(R.string.queue_copy_incompatible, source.name)).assertIsDisplayed()
        compose.onNodeWithText(context.resources.getQuantityString(R.plurals.start_export, 1, 1)).assertIsNotEnabled()
    }

    @Test fun targetSizeTooSmallBlocksQueueBeforeEncoding() {
        val source = SourceVideo("content://test/source", "long.mp4", 1000, 3600000, 640, 360)
        val settings = ExportSettings(preset = Preset.TARGET_SIZE, targetSizeMb = 5)
        val shorter = source.copy(name = "shorter.mp4", durationMs = 1800000)
        var state by mutableStateOf(StudioState(settings = settings,
            jobs = listOf(ExportJob("shorter", shorter, settings), ExportJob("target", source, settings))))
        compose.setContent {
            CineTheme {
                CineApp(state, {}, { updated ->
                    state = state.copy(settings = updated, jobs = state.jobs.map { it.copy(settings = updated) })
                }, {}, {}, {}, {}, {}, {}, {}, { _, _ -> })
            }
        }
        compose.onNodeWithText(context.getString(R.string.queue_target_too_small, shorter.name)).assertIsDisplayed()
        compose.onNodeWithText(context.resources.getQuantityString(R.plurals.start_export, 2, 2)).assertIsNotEnabled()
        compose.onNodeWithText(context.getString(R.string.edit_queue_settings)).performClick()
        val warning = context.getString(R.string.target_minimum_size, source.name, 127)
        compose.onNodeWithText(warning).performScrollTo().assertIsDisplayed()
        compose.onNodeWithText(context.getString(R.string.apply_minimum_target_size, 127)).performScrollTo().performClick()
        assertEquals(127, state.settings.targetSizeMb)
        compose.onNodeWithText(warning).assertDoesNotExist()
        compose.onNodeWithContentDescription(context.getString(R.string.edit_target_size)).performScrollTo().performClick()
        val input = compose.onNode(hasSetTextAction()).performScrollTo()
        input.performTextReplacement("201")
        val confirm = compose.onNodeWithText(context.getString(R.string.apply)).performScrollTo()
        confirm.assertIsNotEnabled()
        input.performTextReplacement("130")
        confirm.performClick()
        assertEquals(130, state.settings.targetSizeMb)
    }

    private fun capture(name: String) {
        compose.waitForIdle()
        val target = File("build/screenshots/$name.png").apply { parentFile?.mkdirs() }
        compose.runOnIdle {
            val dialog = ShadowDialog.getLatestDialog()?.takeIf { it.isShowing }
            val view = dialog?.window?.decorView ?: compose.activity.window.decorView
            val bitmap = Bitmap.createBitmap(view.width, view.height, Bitmap.Config.ARGB_8888)
            view.draw(Canvas(bitmap))
            target.outputStream().use { assertTrue(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
            bitmap.recycle()
        }
        assertTrue("A rendered screen should not be empty", target.length() > 1000)
    }
}
