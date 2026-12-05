// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import android.content.Context
import android.net.Uri
import androidx.media3.common.util.UnstableApi
import kotlinx.coroutines.*
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import org.cineencoder.mobile.R
import org.cineencoder.mobile.data.MediaRepository
import org.cineencoder.mobile.data.StudioStore
import org.cineencoder.mobile.model.*
import java.io.File
import java.util.UUID

@UnstableApi
class ExportCoordinator(private val context: Context) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val media = MediaRepository(context)
    private val store = StudioStore(context)
    private val exporter = VideoExporter(context, media)
    private val ffmpeg = FfmpegRuntime(context)
    private val _state = MutableStateFlow(StudioState(isImporting = true))
    val state = _state.asStateFlow()
    private var queueTask: Job? = null
    private var editorVisible = false
    private var foregroundOnly = false
    private var activeTask: Deferred<VideoExporter.Result>? = null
    private val writes = Channel<StudioState>(Channel.CONFLATED)
    private val initialized = CompletableDeferred<Unit>()
    private val importMutex = Mutex()

    init {
        scope.launch(Dispatchers.IO) {
            for (snapshot in writes) {
                try { store.write(snapshot) }
                catch (_: Exception) { _state.update { it.copy(notice = StudioNotice(context.getString(R.string.error_storage))) } }
            }
        }
        scope.launch {
            val loaded = withContext(Dispatchers.IO) {
                // Only application-owned, abandoned temporary files are removed.
                File(context.cacheDir, "exports").listFiles()?.filter { it.isFile && (it.name.startsWith("cine-") || it.name.startsWith("source-")) }
                    ?.forEach { it.delete() }
                runCatching { store.read() }
            }
            val restored = loaded.getOrElse { StudioState(notice = StudioNotice(context.getString(R.string.error_history))) }
            val capabilities = ffmpeg.capabilities()
            _state.value = restored.copy(capabilities = capabilities, jobs = restored.jobs.map { job ->
                if (restored.isPaused && job.status == JobStatus.RUNNING)
                    job.copy(status = JobStatus.PENDING, progress = 0, error = null)
                else if (job.status == JobStatus.RUNNING || job.status == JobStatus.SAVING)
                    job.copy(status = JobStatus.FAILED, progress = 0, error = context.getString(R.string.error_interrupted))
                else job
            }, isImporting = false)
            initialized.complete(Unit)
            persist()
        }
    }

    fun importVideos(uris: List<Uri>) {
        scope.launch {
            initialized.await()
            importMutex.withLock {
                val sources = uris.distinct()
                _state.update { it.copy(isImporting = true, importTotal = sources.size, importChecked = 0) }
                var failed = 0
                var alreadyQueued = 0
                var firstImportedJobId: String? = null
                for ((index, uri) in sources.withIndex()) {
                    try {
                        if (_state.value.pending.any { it.source.uri == uri.toString() }) {
                            alreadyQueued++
                            continue
                        }
                        val source = media.inspect(uri)
                        val jobId = UUID.randomUUID().toString()
                        _state.update { it.copy(jobs = it.jobs + ExportJob(jobId, source, it.settings)) }
                        if (firstImportedJobId == null) firstImportedJobId = jobId
                    } catch (error: CancellationException) { throw error }
                    catch (_: Exception) { failed++ }
                    finally { _state.update { it.copy(importChecked = index + 1) } }
                }
                val added = sources.size - failed - alreadyQueued
                val notices = buildList {
                    if (added > 0) add(context.resources.getQuantityString(R.plurals.import_added, added, added))
                    if (failed > 0) add(context.resources.getQuantityString(R.plurals.error_import, failed, failed))
                    if (alreadyQueued > 0) add(context.resources.getQuantityString(
                        R.plurals.import_already_queued, alreadyQueued, alreadyQueued))
                }
                _state.update { it.copy(isImporting = false, importTotal = 0, importChecked = 0,
                    notice = if (notices.isEmpty()) it.notice else StudioNotice(notices.joinToString("\n"), importedJobId = firstImportedJobId)) }
                persist()
            }
        }
    }

    fun updateSettings(requestedSettings: ExportSettings) {
        val settings = FormatCatalog.normalize(requestedSettings)
        _state.update { state -> state.copy(settings = settings, jobs = state.jobs.map {
            if (it.status == JobStatus.PENDING) it.copy(settings = settings) else it
        }) }
        persist()
    }

    fun setEditorVisible(visible: Boolean) {
        editorVisible = visible
        if (!visible && foregroundOnly && _state.value.isProcessing) {
            showNotice(context.getString(R.string.export_foreground_interrupted))
            queueTask?.cancel()
        }
    }

    fun onServiceStartRejected() {
        if (_state.value.isProcessing) return
        if (!editorVisible) {
            showNotice(context.getString(R.string.error_service))
            return
        }
        if (_state.value.isImporting || _state.value.pending.isEmpty()) return
        showNotice(context.getString(R.string.export_foreground_only))
        startQueue(inEditorOnly = true)
    }

    fun startQueue(inEditorOnly: Boolean = false) {
        if (_state.value.isProcessing || _state.value.isImporting || _state.value.pending.isEmpty()) return
        foregroundOnly = inEditorOnly
        _state.update { it.copy(isProcessing = true, isPaused = false) }
        queueTask = scope.launch {
            try {
                while (isActive && !_state.value.isPaused) {
                    val job = _state.value.pending.firstOrNull() ?: break
                    changeJob(job.id) { it.copy(status = JobStatus.RUNNING, progress = 0, error = null) }
                    persist()
                    try {
                        supervisorScope {
                            val task = async {
                                exporter.export(job, _state.value.capabilities,
                                    onProgress = { progress -> changeJob(job.id) { it.copy(progress = progress) } },
                                    onSaving = { changeJob(job.id) { it.copy(status = JobStatus.SAVING, progress = 100) } },
                                    onPublished = { result ->
                                        changeJob(job.id) { it.copy(status = JobStatus.COMPLETED, progress = 100,
                                            outputUri = result.uri.toString(), outputSize = result.size) }
                                        persist()
                                    },
                                )
                            }
                            activeTask = task
                            task.await()
                        }
                    } catch (error: CancellationException) {
                        changeJob(job.id) {
                            if (it.status == JobStatus.COMPLETED) it else it.copy(status = JobStatus.CANCELLED, progress = 0)
                        }
                        currentCoroutineContext().ensureActive()
                    } catch (error: Exception) {
                        val message = if (error is TargetSizeException)
                            context.getString(R.string.error_target)
                        else context.getString(R.string.error_export, error.message.orEmpty().take(220))
                        changeJob(job.id) { it.copy(status = JobStatus.FAILED, error = message) }
                    } finally {
                        activeTask = null
                        persist()
                    }
                }
            } finally {
                foregroundOnly = false
                _state.update { it.copy(isProcessing = false, isPaused = it.isPaused && it.pending.isNotEmpty()) }
                persist()
            }
        }
    }

    fun cancel(id: String) {
        val job = _state.value.jobs.firstOrNull { it.id == id } ?: return
        if (job.status == JobStatus.RUNNING || job.status == JobStatus.SAVING) activeTask?.cancel()
        else if (job.status == JobStatus.PENDING) changeJob(id) { it.copy(status = JobStatus.CANCELLED) }
        persist()
    }

    fun pauseQueue() {
        val state = _state.value
        if (!state.isProcessing || state.isPaused || state.active == null || state.pending.isEmpty()) return
        _state.update { it.copy(isPaused = true) }
        persist()
    }

    fun cancelScheduledPause() {
        _state.update { if (it.isProcessing && it.isPaused) it.copy(isPaused = false) else it }
        persist()
    }

    fun stopQueue(message: String? = null) {
        queueTask?.cancel()
        _state.update { state -> state.copy(isPaused = false, notice = message?.let(::StudioNotice) ?: state.notice, jobs = state.jobs.map {
            if (it.status == JobStatus.PENDING) it.copy(status = JobStatus.CANCELLED) else it
        }) }
        persist()
    }

    fun retry(id: String) {
        changeJob(id) { job ->
            if (job.status == JobStatus.FAILED || job.status == JobStatus.CANCELLED)
                job.copy(status = JobStatus.PENDING, progress = 0, error = null, settings = _state.value.settings)
            else job
        }
        persist()
    }

    fun remove(id: String) {
        _state.update { state -> state.copy(jobs = state.jobs.filterNot {
            it.id == id && it.status != JobStatus.RUNNING && it.status != JobStatus.SAVING
        }) }
        persist()
    }

    fun clearLibrary() {
        _state.update { state -> state.copy(jobs = state.jobs.filterNot { it.status == JobStatus.COMPLETED }) }
        persist()
    }

    fun clearQueue() {
        _state.update { state ->
            if (state.isProcessing || state.isImporting) state
            else state.copy(jobs = state.completed, isPaused = false)
        }
        persist()
    }

    fun showNotice(message: String) { _state.update { it.copy(notice = StudioNotice(message)) } }
    fun dismissNotice(notice: StudioNotice) {
        _state.update { if (it.notice === notice) it.copy(notice = null) else it }
    }
    private fun changeJob(id: String, transform: (ExportJob) -> ExportJob) {
        _state.update { state -> state.copy(jobs = state.jobs.map { if (it.id == id) transform(it) else it }) }
    }
    private fun persist() { writes.trySend(_state.value) }
}
