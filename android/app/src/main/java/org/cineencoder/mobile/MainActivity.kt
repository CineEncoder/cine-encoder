// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile

import android.Manifest
import android.content.ClipData
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.content.IntentCompat
import androidx.core.net.toUri
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.lifecycleScope
import androidx.media3.common.util.UnstableApi
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.cineencoder.mobile.export.ExportService
import org.cineencoder.mobile.ui.CineApp
import org.cineencoder.mobile.ui.CineTheme

@UnstableApi
class MainActivity : ComponentActivity() {
    private val coordinator get() = (application as CineApplication).coordinator

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        if (savedInstanceState == null) importShared(intent)
        setContent {
            val state = coordinator.state.collectAsStateWithLifecycle()
            val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
                uris.forEach { uri ->
                    runCatching { contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION) }
                }
                coordinator.importVideos(uris)
            }
            val notifications = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { _: Boolean -> }
            CineTheme {
                CineApp(
                    state = state.value,
                    onAdd = { picker.launch(arrayOf("video/*", "application/mxf", "application/octet-stream")) },
                    onSettings = coordinator::updateSettings,
                    onStart = {
                        // Start from the visible activity before the permission dialog can pause it.
                        if (ExportService.start(this) && Build.VERSION.SDK_INT >= 33 &&
                            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                            notifications.launch(Manifest.permission.POST_NOTIFICATIONS)
                        }
                        Unit
                    },
                    onStop = { coordinator.stopQueue() },
                    onPause = coordinator::pauseQueue,
                    onCancelScheduledPause = coordinator::cancelScheduledPause,
                    onCancel = coordinator::cancel,
                    onRemove = coordinator::remove,
                    onRetry = coordinator::retry,
                    onClear = coordinator::clearQueue,
                    onDismissNotice = coordinator::dismissNotice,
                    onOpen = { uri, share -> openOutput(uri, share) },
                    onClearLibrary = coordinator::clearLibrary,
                )
            }
        }
    }

    override fun onStart() {
        super.onStart()
        coordinator.setEditorVisible(true)
    }

    override fun onStop() {
        coordinator.setEditorVisible(false)
        super.onStop()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        importShared(intent)
    }

    private fun importShared(intent: Intent?) {
        val uris = when (intent?.action) {
            Intent.ACTION_SEND -> listOfNotNull(IntentCompat.getParcelableExtra(intent, Intent.EXTRA_STREAM, Uri::class.java))
            Intent.ACTION_SEND_MULTIPLE -> IntentCompat.getParcelableArrayListExtra(intent, Intent.EXTRA_STREAM, Uri::class.java).orEmpty()
            else -> emptyList()
        }.filter { it.scheme == "content" }
        uris.forEach { uri -> runCatching { contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION) } }
        if (uris.isNotEmpty()) coordinator.importVideos(uris)
    }

    private fun openOutput(rawUri: String, share: Boolean) {
        lifecycleScope.launch {
            val uri = rawUri.toUri()
            val available = withContext(Dispatchers.IO) {
                runCatching { contentResolver.openFileDescriptor(uri, "r")?.use { true } ?: false }.getOrDefault(false)
            }
            if (!available) { coordinator.showNotice(getString(R.string.error_missing_output)); return@launch }
            val mime = withContext(Dispatchers.IO) { runCatching { contentResolver.getType(uri) }.getOrNull() }
                ?: coordinator.state.value.jobs.firstOrNull { it.outputUri == rawUri }?.settings?.container?.mime ?: "video/*"
            val intent = if (share) Intent(Intent.ACTION_SEND).apply {
                type = mime
                putExtra(Intent.EXTRA_STREAM, uri)
                clipData = ClipData.newRawUri("video", uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            } else Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, mime)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            runCatching { startActivity(if (share) Intent.createChooser(intent, getString(R.string.share)) else intent) }
                .onFailure {
                    val message = if (share) R.string.error_share_output else R.string.error_no_player
                    coordinator.showNotice(getString(message))
                }
        }
    }
}
