// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.ui

import android.graphics.Bitmap
import android.net.Uri
import android.util.Size
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowForward
import androidx.compose.material.icons.automirrored.rounded.Undo
import androidx.compose.material.icons.automirrored.rounded.VolumeOff
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.res.pluralStringResource
import androidx.core.net.toUri
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.tooling.preview.Preview
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.cineencoder.mobile.BuildConfig
import org.cineencoder.mobile.R
import org.cineencoder.mobile.model.*
import kotlin.math.roundToInt

private enum class Destination { STUDIO, QUEUE, LIBRARY }

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun CineApp(
    state: StudioState,
    onAdd: () -> Unit,
    onSettings: (ExportSettings) -> Unit,
    onStart: () -> Unit,
    onStop: () -> Unit,
    onCancel: (String) -> Unit,
    onRemove: (String) -> Unit,
    onRetry: (String) -> Unit,
    onClear: () -> Unit,
    onDismissNotice: (StudioNotice) -> Unit,
    onOpen: (String, Boolean) -> Unit,
    onClearLibrary: () -> Unit = {},
    onPause: () -> Unit = {},
    onCancelScheduledPause: () -> Unit = {},
) {
    var destination by rememberSaveable { mutableStateOf(Destination.STUDIO) }
    var showSettings by rememberSaveable { mutableStateOf(false) }
    var showAbout by rememberSaveable { mutableStateOf(false) }
    var clearTarget by rememberSaveable { mutableStateOf<Destination?>(null) }
    val queuedCount = state.pending.size + if (state.active == null) 0 else 1
    val studioListState = rememberLazyListState()
    val queueListState = rememberLazyListState()
    val libraryListState = rememberLazyListState()
    val listState = when (destination) {
        Destination.STUDIO -> studioListState
        Destination.QUEUE -> queueListState
        Destination.LIBRARY -> libraryListState
    }
    var revealJob by remember { mutableStateOf<String?>(null) }
    val queue = state.jobs.filter { it.status != JobStatus.COMPLETED }
    val queueWarnings = remember(state.jobs, state.capabilities) {
        state.pending.mapNotNull { job ->
            val warning = when {
                !FormatCatalog.available(job.settings, state.capabilities) -> R.string.queue_format_unavailable
                !FormatCatalog.copyCompatible(job.settings, job.source) -> R.string.queue_copy_incompatible
                job.settings.preset == Preset.TARGET_SIZE &&
                    runCatching { ExportPlanner.plan(job.source, job.settings) }.exceptionOrNull() is TargetSizeException ->
                    R.string.queue_target_too_small
                else -> null
            }
            warning?.let { job.id to it }
        }.toMap()
    }
    val canClearQueue = !state.isProcessing && !state.isImporting && queue.isNotEmpty()
    val queueHeaderCount = if (state.isImporting || canClearQueue) 3 else 2
    LaunchedEffect(destination, revealJob, queue, queueHeaderCount) {
        val id = revealJob ?: return@LaunchedEffect
        if (destination == Destination.QUEUE) {
            val index = queue.indexOfFirst { it.id == id }
            if (index >= 0) queueListState.scrollToItem(index + queueHeaderCount)
            revealJob = null
        }
    }
    val context = LocalContext.current
    val snackbar = remember { SnackbarHostState() }
    LaunchedEffect(state.notice) {
        state.notice?.let { notice ->
            val multiline = '\n' in notice.message
            val showImportedJob = notice.importedJobId != null
            val result = snackbar.showSnackbar(
                message = notice.message,
                actionLabel = if (showImportedJob) context.getString(R.string.show_imported_job) else null,
                withDismissAction = multiline,
                duration = if (multiline || showImportedJob) SnackbarDuration.Long else SnackbarDuration.Short,
            )
            if (result == SnackbarResult.ActionPerformed) {
                revealJob = notice.importedJobId
                destination = Destination.QUEUE
            }
            onDismissNotice(notice)
        }
    }
    Scaffold(
        containerColor = Ink,
        contentWindowInsets = WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal + WindowInsetsSides.Top),
        snackbarHost = { SnackbarHost(snackbar) },
        topBar = { BrandBar(onSettings = { showSettings = true }, onAbout = { showAbout = true }) },
        bottomBar = {
            Column(Modifier.background(Ink)) {
                AnimatedVisibility(state.isProcessing || state.pending.isNotEmpty()) {
                    ExportBar(state, queueWarnings, onStart, onStop, onPause, onCancelScheduledPause, { showSettings = true }) { jobId ->
                        revealJob = jobId
                        destination = Destination.QUEUE
                    }
                }
                NavigationBar(containerColor = Ink, tonalElevation = 0.dp, modifier = Modifier.borderTop()) {
                    listOf(
                        Triple(Destination.STUDIO, R.string.studio, Icons.Rounded.Tune),
                        Triple(Destination.QUEUE, R.string.queue, Icons.Rounded.Layers),
                        Triple(Destination.LIBRARY, R.string.library, Icons.Rounded.VideoLibrary),
                    ).forEach { (target, label, icon) ->
                        NavigationBarItem(
                            selected = destination == target,
                            onClick = { destination = target },
                            icon = {
                                BadgedBox(badge = {
                                    if (target == Destination.QUEUE && queuedCount > 0) Badge(containerColor = Mint, contentColor = Ink) { Text(queuedCount.toString()) }
                                }) { Icon(icon, null, Modifier.size(22.dp)) }
                            },
                            label = { Text(stringResource(label), fontSize = 11.sp) },
                            colors = NavigationBarItemDefaults.colors(selectedIconColor = Mint, selectedTextColor = Mint,
                                unselectedIconColor = Muted, unselectedTextColor = Muted, indicatorColor = Mint.copy(alpha = .09f)),
                        )
                    }
                }
            }
        },
    ) { padding ->
        Box(Modifier.fillMaxSize().padding(padding), contentAlignment = Alignment.TopCenter) {
            LazyColumn(
                state = listState,
                modifier = Modifier.fillMaxHeight().widthIn(max = 720.dp).fillMaxWidth(),
                contentPadding = PaddingValues(start = 24.dp, end = 24.dp, top = 10.dp, bottom = 28.dp),
                verticalArrangement = Arrangement.spacedBy(if (destination == Destination.STUDIO) 12.dp else 20.dp),
            ) {
                when (destination) {
                    Destination.STUDIO -> {
                        item { Hero(state, onAdd) }
                        item {
                            val message = when {
                                state.settings.videoCodec == VideoCodec.COPY -> R.string.presets_unavailable_copy
                                state.settings.videoCodec.isEditingCodec -> R.string.presets_unavailable_editing
                                else -> R.string.preset_subtitle
                            }
                            Text(stringResource(message), style = MaterialTheme.typography.bodyMedium, color = Muted)
                        }
                        item {
                            Column(Modifier.selectableGroup(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                                Preset.entries.chunked(2).forEach { pair ->
                                    Row(Modifier.height(IntrinsicSize.Min), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                                        pair.forEach { preset ->
                                            val enabled = presetEnabled(state.settings, preset)
                                            PresetCard(preset, enabled && state.settings.preset == preset,
                                                Modifier.weight(1f).fillMaxHeight(), enabled) {
                                                onSettings(state.settings.copy(preset = preset))
                                                if (preset == Preset.TARGET_SIZE) showSettings = true
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        item { SettingsSummary(state.settings) { showSettings = true } }
                        if (state.active != null || state.pending.isNotEmpty()) {
                            item {
                                SectionTitle(stringResource(R.string.queue), stringResource(R.string.queue_badge, queuedCount)) { destination = Destination.QUEUE }
                            }
                            items(state.jobs.filter { it.status == JobStatus.RUNNING || it.status == JobStatus.SAVING || it.status == JobStatus.PENDING }.take(2), key = { "home-${it.id}" }) { job ->
                                VideoCard(job, onCancel, onRemove, onRetry, onOpen, onEditBlockedSettings = if (job.id in queueWarnings) ({ showSettings = true }) else null)
                            }
                        } else if (state.completed.isNotEmpty()) {
                            item { SectionTitle(stringResource(R.string.recent_exports), stringResource(R.string.see_all)) { destination = Destination.LIBRARY } }
                            items(state.completed.takeLast(2).reversed(), key = { "recent-${it.id}" }) { job -> VideoCard(job, onCancel, onRemove, onRetry, onOpen) }
                        }
                        item { PrivacyCard() }
                    }
                    Destination.QUEUE -> {
                        item { PageHeading(R.string.queue_title, R.string.queue_description) }
                        item {
                            Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                                OutlinedButton(onClick = onAdd, enabled = !state.isImporting, border = BorderStroke(1.dp, Line), shape = RoundedCornerShape(14.dp)) {
                                    Icon(Icons.Rounded.Add, null, Modifier.size(18.dp)); Spacer(Modifier.width(6.dp)); Text(stringResource(R.string.add_more))
                                }
                            }
                        }
                        if (state.isImporting) item { Text(importStatus(state), color = Muted) }
                        if (queue.isEmpty()) item { EmptyState(Icons.Rounded.Movie, R.string.queue_empty_title, R.string.queue_empty_description) }
                        if (canClearQueue) item {
                            TextButton(onClick = { clearTarget = Destination.QUEUE }) { Text(stringResource(R.string.clear_queue)) }
                        }
                        items(queue, key = { it.id }) { job ->
                            VideoCard(job, onCancel, onRemove, onRetry, onOpen, onEditBlockedSettings = if (job.id in queueWarnings) ({ showSettings = true }) else null)
                        }
                    }
                    Destination.LIBRARY -> {
                        item { PageHeading(R.string.library_title, R.string.library_description) }
                        if (state.completed.isEmpty()) item { EmptyState(Icons.Rounded.VideoLibrary, R.string.library_empty_title, R.string.library_empty_description) }
                        else {
                            val totalOutputSize = state.completed.takeIf { jobs -> jobs.all { it.outputSize > 0 } }
                                ?.sumOf { it.outputSize }
                            item {
                                Surface(color = Mint.copy(alpha = .08f), shape = RoundedCornerShape(20.dp), border = BorderStroke(1.dp, Mint.copy(alpha = .15f))) {
                                    Row(Modifier.padding(18.dp), verticalAlignment = Alignment.CenterVertically) {
                                        Icon(Icons.Rounded.CheckCircle, null, tint = Mint)
                                        Spacer(Modifier.width(12.dp))
                                        Column {
                                            Text(if (totalOutputSize != null) stringResource(R.string.library_output_size, formatBytes(totalOutputSize)) else stringResource(R.string.finished_exports), color = Mint, style = MaterialTheme.typography.titleMedium)
                                            Text(pluralStringResource(R.plurals.video_count, state.completed.size, state.completed.size), color = Muted, style = MaterialTheme.typography.bodyMedium)
                                        }
                                    }
                                }
                            }
                            item { TextButton(onClick = { clearTarget = Destination.LIBRARY }) { Text(stringResource(R.string.clear_library)) } }
                            items(state.completed.reversed(), key = { it.id }) { job -> VideoCard(job, onCancel, onRemove, onRetry, onOpen) }
                        }
                    }
                }
            }
        }
    }
    clearTarget?.let { target ->
        val library = target == Destination.LIBRARY
        val title = if (library) R.string.clear_library else R.string.clear_queue
        val description = if (library) R.string.clear_library_description else R.string.clear_queue_description
        AlertDialog(
            onDismissRequest = { clearTarget = null },
            title = { Text(stringResource(title)) },
            text = { Text(stringResource(description)) },
            confirmButton = {
                TextButton(onClick = {
                    clearTarget = null
                    if (library) onClearLibrary() else onClear()
                }) { Text(stringResource(title)) }
            },
            dismissButton = {
                TextButton(onClick = { clearTarget = null }) { Text(stringResource(R.string.cancel)) }
            },
        )
    }
    if (showSettings) ModalBottomSheet(onDismissRequest = { showSettings = false }, containerColor = Panel, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true)) {
        val targetWarning = state.pending.mapNotNull { job ->
            if (queueWarnings[job.id] != R.string.queue_target_too_small) return@mapNotNull null
            val error = runCatching { ExportPlanner.plan(job.source, job.settings) }
                .exceptionOrNull() as? TargetSizeException ?: return@mapNotNull null
            job.source.name to error.minimumSizeMb
        }.maxByOrNull { it.second }
        ExportSettingsSheet(
            settings = state.settings,
            capabilities = state.capabilities,
            targetWarning = targetWarning,
            onChange = { onSettings(FormatCatalog.normalize(it)) },
            onDone = { showSettings = false },
        )
    }
    if (showAbout) ModalBottomSheet(onDismissRequest = { showAbout = false }, containerColor = Panel) { AboutSheet() }
}

@Composable
private fun BrandBar(onSettings: () -> Unit, onAbout: () -> Unit) {
    Row(Modifier.fillMaxWidth().windowInsetsPadding(WindowInsets.statusBars).padding(horizontal = 24.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
        Icon(painterResource(R.drawable.ic_cine), null, tint = Color.Unspecified, modifier = Modifier.size(32.dp))
        Spacer(Modifier.width(10.dp))
        Column(Modifier.weight(1f)) {
            Text("CINE ENCODER", fontWeight = FontWeight.Bold, fontSize = 14.sp, letterSpacing = 2.sp, color = Paper)
            Text("MOBILE", fontSize = 9.sp, letterSpacing = 2.sp, color = Muted)
        }
        IconButton(onClick = onSettings) {
            Icon(Icons.Rounded.Tune, stringResource(R.string.settings), tint = Mint, modifier = Modifier.size(22.dp))
        }
        IconButton(onClick = onAbout, modifier = Modifier.size(44.dp).clip(CircleShape).background(Panel)) {
            Icon(Icons.Rounded.Info, stringResource(R.string.about), tint = Muted, modifier = Modifier.size(19.dp))
        }
    }
}

@Composable
private fun importStatus(state: StudioState): String =
    if (state.importTotal > 1) stringResource(R.string.import_progress, state.importChecked, state.importTotal)
    else stringResource(R.string.importing)

@Composable
private fun Hero(state: StudioState, onAdd: () -> Unit) {
    val isImporting = state.isImporting
    Column {
        SectionLabel(R.string.mobile_studio, Modifier.padding(bottom = 8.dp))
        Text(stringResource(R.string.hero_description), color = Muted, style = MaterialTheme.typography.bodyMedium)
        Spacer(Modifier.height(12.dp))
        Surface(
            modifier = Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(24.dp),
            color = Panel,
            border = BorderStroke(1.dp, Line),
        ) {
            Box(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 8.dp), contentAlignment = Alignment.Center) {
                OutlinedButton(
                    onClick = onAdd,
                    enabled = !isImporting,
                    modifier = Modifier.fillMaxWidth().heightIn(min = 56.dp),
                    shape = RoundedCornerShape(18.dp),
                    border = BorderStroke(1.dp, if (isImporting) Line else Mint.copy(alpha = .38f)),
                    colors = ButtonDefaults.outlinedButtonColors(
                        containerColor = PanelRaised,
                        contentColor = Paper,
                        disabledContainerColor = PanelRaised,
                        disabledContentColor = Muted,
                    ),
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 9.dp),
                ) {
                    Box(
                        Modifier.size(36.dp).clip(RoundedCornerShape(11.dp)).background(Mint.copy(alpha = .14f)),
                        contentAlignment = Alignment.Center,
                    ) {
                        if (isImporting) CircularProgressIndicator(Modifier.size(18.dp), strokeWidth = 2.dp, color = Mint)
                        else Icon(Icons.Rounded.Add, null, tint = Mint, modifier = Modifier.size(22.dp))
                    }
                    Spacer(Modifier.width(12.dp))
                    Text(
                        if (isImporting) importStatus(state) else stringResource(R.string.add_videos),
                        modifier = Modifier.weight(1f),
                        fontWeight = FontWeight.Bold,
                    )
                    if (!isImporting) {
                        Spacer(Modifier.width(8.dp))
                        Icon(Icons.AutoMirrored.Rounded.ArrowForward, null, tint = Mint, modifier = Modifier.size(18.dp))
                    }
                }
            }
        }
    }
}

@Composable
private fun PresetCard(preset: Preset, selected: Boolean, modifier: Modifier, enabled: Boolean = true, onClick: () -> Unit) {
    val accent = when (preset) { Preset.BALANCED -> Mint; Preset.COMPACT -> Lavender; Preset.QUALITY -> Amber; Preset.TARGET_SIZE -> Color(0xFF8BC9F5) }
    val background by animateColorAsState(if (selected) accent.copy(alpha = .1f) else Panel, label = "preset")
    val label = stringResource(presetTitle(preset))
    Surface(
        modifier = modifier.alpha(if (enabled) 1f else .4f).clip(RoundedCornerShape(18.dp)).selectable(selected = selected, enabled = enabled, role = Role.RadioButton, onClick = onClick)
            .semantics { contentDescription = label },
        color = background, shape = RoundedCornerShape(18.dp),
        border = BorderStroke(1.dp, if (selected) accent.copy(alpha = .65f) else Line.copy(alpha = .7f)),
    ) {
        Column(Modifier.padding(12.dp).heightIn(min = 88.dp)) {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Icon(when (preset) { Preset.BALANCED -> Icons.Rounded.AutoAwesome; Preset.COMPACT -> Icons.Rounded.Compress; Preset.QUALITY -> Icons.Rounded.HighQuality; Preset.TARGET_SIZE -> Icons.Rounded.Tune }, null, tint = accent, modifier = Modifier.size(23.dp))
                if (selected) Icon(Icons.Rounded.CheckCircle, null, tint = accent, modifier = Modifier.size(17.dp))
                else Box(Modifier.size(16.dp).border(1.dp, Line, CircleShape))
            }
            Spacer(Modifier.height(7.dp))
            Text(label, style = MaterialTheme.typography.titleMedium, color = Paper)
            Spacer(Modifier.height(4.dp))
            Text(stringResource(presetDescription(preset)), color = Muted, fontSize = 11.sp, lineHeight = 16.sp)
        }
    }
}

private fun presetTitle(preset: Preset) = when (preset) {
    Preset.BALANCED -> R.string.preset_balanced; Preset.COMPACT -> R.string.preset_compact
    Preset.QUALITY -> R.string.preset_quality; Preset.TARGET_SIZE -> R.string.preset_target
}
private fun presetDescription(preset: Preset) = when (preset) {
    Preset.BALANCED -> R.string.preset_balanced_description; Preset.COMPACT -> R.string.preset_compact_description
    Preset.QUALITY -> R.string.preset_quality_description; Preset.TARGET_SIZE -> R.string.preset_target_description
}

@Composable
private fun exportFormatSummary(settings: ExportSettings): String {
    val format = FormatCatalog.summary(settings)
    return if (settings.removeAudio) "$format · ${stringResource(R.string.export_without_audio)}" else format
}

@Composable
private fun resolutionLabel(resolution: Resolution): String =
    if (resolution == Resolution.ORIGINAL) stringResource(R.string.original) else "${resolution.shortEdge}p"

@Composable
private fun SettingsSummary(settings: ExportSettings, onClick: () -> Unit) {
    Surface(onClick = onClick, color = Panel, shape = RoundedCornerShape(15.dp), border = BorderStroke(1.dp, Line)) {
        Row(Modifier.padding(14.dp), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Rounded.Tune, null, tint = Muted, modifier = Modifier.size(19.dp))
            Spacer(Modifier.width(10.dp))
            val format = exportFormatSummary(settings)
            val summary = if (settings.videoCodec == VideoCodec.COPY) format
                else "$format / ${resolutionLabel(settings.resolution)}"
            Text(summary,
                fontSize = 12.sp, color = Muted, modifier = Modifier.weight(1f), maxLines = 2, overflow = TextOverflow.Ellipsis)
            if (settings.removeAudio) { Icon(Icons.AutoMirrored.Rounded.VolumeOff, null, tint = Muted, modifier = Modifier.size(16.dp)); Spacer(Modifier.width(8.dp)) }
            Icon(Icons.Rounded.ChevronRight, stringResource(R.string.settings), tint = Muted, modifier = Modifier.size(18.dp))
        }
    }
}

@Composable
private fun PrivacyCard() {
    Row(Modifier.fillMaxWidth().padding(vertical = 5.dp), verticalAlignment = Alignment.Top) {
        Box(Modifier.size(38.dp).clip(RoundedCornerShape(12.dp)).background(Mint.copy(alpha = .08f)), contentAlignment = Alignment.Center) {
            Icon(Icons.Rounded.Shield, null, tint = Mint, modifier = Modifier.size(20.dp))
        }
        Spacer(Modifier.width(12.dp))
        Column {
            Text(stringResource(R.string.private_title), color = Paper, fontSize = 13.sp, fontWeight = FontWeight.Medium)
            Spacer(Modifier.height(4.dp))
            Text(stringResource(R.string.private_description), color = Muted, fontSize = 11.sp, lineHeight = 17.sp)
        }
    }
}

@Composable
private fun SectionLabel(title: Int, modifier: Modifier = Modifier) {
    Row(modifier, verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(5.dp).clip(CircleShape).background(Mint))
        Spacer(Modifier.width(7.dp))
        Text(stringResource(title), color = Mint, style = MaterialTheme.typography.labelSmall)
    }
}

@Composable
private fun PageHeading(title: Int, subtitle: Int) {
    Column(Modifier.padding(top = 10.dp, bottom = 5.dp)) {
        SectionLabel(title)
        Spacer(Modifier.height(14.dp))
        Text(stringResource(subtitle), style = MaterialTheme.typography.bodyMedium, color = Muted)
    }
}

@Composable
private fun EmptyState(icon: ImageVector, title: Int, description: Int? = null) {
    Column(Modifier.fillMaxWidth().padding(vertical = 42.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(78.dp).clip(RoundedCornerShape(25.dp)).background(PanelRaised), contentAlignment = Alignment.Center) {
            Icon(icon, null, tint = Mint.copy(alpha = .7f), modifier = Modifier.size(34.dp))
        }
        Spacer(Modifier.height(23.dp))
        Text(stringResource(title), style = MaterialTheme.typography.titleMedium)
        if (description != null) {
            Spacer(Modifier.height(9.dp))
            Text(stringResource(description), color = Muted, style = MaterialTheme.typography.bodyMedium,
                textAlign = androidx.compose.ui.text.style.TextAlign.Center, modifier = Modifier.widthIn(max = 270.dp))
        }
    }
}

@Composable
private fun SectionTitle(title: String, action: String, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
        TextButton(onClick = onClick) { Text(action, fontSize = 11.sp) }
    }
}

@Composable
@OptIn(ExperimentalMaterial3Api::class)
private fun VideoCard(job: ExportJob, onCancel: (String) -> Unit, onRemove: (String) -> Unit, onRetry: (String) -> Unit, onOpen: (String, Boolean) -> Unit, onEditBlockedSettings: (() -> Unit)? = null) {
    val blocked = onEditBlockedSettings != null
    val active = job.status == JobStatus.RUNNING || job.status == JobStatus.SAVING
    val finished = job.status == JobStatus.COMPLETED
    val context = LocalContext.current
    val outputName = job.outputUri?.takeIf { finished }?.let { uri ->
        key(uri) {
            val name by produceState<String?>(null) {
                value = withContext(Dispatchers.IO) {
                    runCatching {
                        val column = android.provider.OpenableColumns.DISPLAY_NAME
                        context.contentResolver.query(uri.toUri(), arrayOf(column), null, null, null)?.use { cursor ->
                            if (cursor.moveToFirst()) cursor.getString(cursor.getColumnIndexOrThrow(column)) else null
                        }
                    }.getOrNull()
                }
            }
            name
        }
    }
    val plan = remember(job.source, job.settings) { runCatching { ExportPlanner.plan(job.source, job.settings) } }
    val estimated = plan.getOrNull()?.estimatedBytes?.takeIf { it > 0 }
    val estimateHint = if (plan.exceptionOrNull() is TargetSizeException) R.string.estimate_unavailable else R.string.size_variable
    Surface(color = Panel, shape = RoundedCornerShape(20.dp), border = BorderStroke(1.dp, if (active) Mint.copy(alpha = .4f) else Line)) {
        Column(Modifier.padding(14.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                VideoThumbnail(job.outputUri ?: job.source.uri, Modifier.size(width = 66.dp, height = 78.dp))
                Spacer(Modifier.width(12.dp))
                Column(Modifier.weight(1f)) {
                    val filename = outputName?.takeIf { it.isNotBlank() } ?: job.source.name
                    var truncated by remember(filename) { mutableStateOf(false) }
                    TooltipBox(
                        positionProvider = TooltipDefaults.rememberPlainTooltipPositionProvider(),
                        tooltip = { PlainTooltip { Text(filename) } },
                        state = rememberTooltipState(),
                        enableUserInput = truncated,
                    ) {
                        Text(
                            filename,
                            style = MaterialTheme.typography.titleMedium,
                            maxLines = 2,
                            overflow = TextOverflow.Ellipsis,
                            fontSize = 13.sp,
                            onTextLayout = { truncated = it.hasVisualOverflow },
                        )
                    }
                    Spacer(Modifier.height(5.dp))
                    Text("${formatDuration(job.source.durationMs)} · ${job.source.width} × ${job.source.height}", fontSize = 10.sp, color = Muted)
                    Text(exportFormatSummary(job.settings), fontSize = 10.sp, color = Muted, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    if (job.settings.videoCodec != VideoCodec.COPY) {
                        val resolutionLabel = resolutionLabel(job.settings.resolution)
                        val details = if (job.settings.videoCodec.isEditingCodec) resolutionLabel
                            else "${stringResource(presetTitle(job.settings.preset))} · $resolutionLabel"
                        Text(details, fontSize = 11.sp, color = Muted)
                    }
                    Spacer(Modifier.height(6.dp))
                    val sourceSize = if (job.source.size > 0) formatBytes(job.source.size) else stringResource(R.string.unknown_file_size)
                    val outputSize = if (job.outputSize > 0) formatBytes(job.outputSize) else stringResource(R.string.unknown_file_size)
                    Text(if (finished) stringResource(R.string.size_change, sourceSize, outputSize)
                        else if (estimated != null) "$sourceSize → ${stringResource(R.string.estimated_size, formatBytes(estimated))}"
                        else stringResource(estimateHint), color = if (finished) Mint else Muted, fontSize = 11.sp)
                }
                val dismissLabel = when {
                    active -> R.string.cancel_current_export
                    finished -> R.string.remove_from_library
                    else -> R.string.remove
                }
                IconButton(onClick = { if (active) onCancel(job.id) else onRemove(job.id) }, modifier = Modifier.size(48.dp)) {
                    Icon(
                        if (active) Icons.Rounded.Stop else Icons.Rounded.Close,
                        stringResource(dismissLabel),
                        tint = Muted,
                        modifier = Modifier.size(18.dp),
                    )
                }
            }
            Spacer(Modifier.height(12.dp))
            if (active) {
                val progress by animateFloatAsState(job.progress / 100f, label = "progress")
                if (job.status == JobStatus.SAVING || job.progress == 0) LinearProgressIndicator(modifier = Modifier.fillMaxWidth().height(3.dp).clip(CircleShape), color = Mint, trackColor = Line)
                else LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth().height(3.dp).clip(CircleShape), color = Mint, trackColor = Line)
                Spacer(Modifier.height(9.dp))
            }
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                val status = if (blocked) stringResource(R.string.queue_job_blocked) else jobStatusText(job)
                val statusColor = when {
                    finished || active -> Mint
                    blocked || job.status == JobStatus.FAILED -> MaterialTheme.colorScheme.error
                    else -> Muted
                }
                Box(Modifier.size(5.dp).clip(CircleShape).background(statusColor))
                Spacer(Modifier.width(6.dp))
                if (onEditBlockedSettings != null) {
                    TextButton(onClick = onEditBlockedSettings, contentPadding = PaddingValues(horizontal = 6.dp)) {
                        Text(status, fontSize = 11.sp, color = statusColor)
                    }
                } else {
                    Text(status, fontSize = 11.sp, color = statusColor, modifier = Modifier.weight(1f))
                }
                if (finished && job.outputUri != null) {
                    IconButton(onClick = { onOpen(job.outputUri, false) }, modifier = Modifier.size(48.dp)) { Icon(Icons.Rounded.PlayArrow, stringResource(R.string.play), tint = Mint, modifier = Modifier.size(22.dp)) }
                    IconButton(onClick = { onOpen(job.outputUri, true) }, modifier = Modifier.size(48.dp)) { Icon(Icons.Rounded.Share, stringResource(R.string.share), tint = Mint, modifier = Modifier.size(19.dp)) }
                } else if (job.status == JobStatus.FAILED || job.status == JobStatus.CANCELLED) {
                    TextButton(onClick = { onRetry(job.id) }, contentPadding = PaddingValues(horizontal = 8.dp)) { Text(stringResource(R.string.retry), fontSize = 11.sp) }
                }
            }
            job.error?.let { Text(it, color = MaterialTheme.colorScheme.error, fontSize = 11.sp, lineHeight = 17.sp, modifier = Modifier.padding(top = 6.dp)) }
        }
    }
}

@Composable
private fun VideoThumbnail(uri: String, modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val bitmap by produceState<Bitmap?>(null, uri) {
        value = withContext(Dispatchers.IO) { runCatching { context.contentResolver.loadThumbnail(uri.toUri(), Size(180, 180), null) }.getOrNull() }
    }
    Box(modifier.clip(RoundedCornerShape(12.dp)).background(Brush.linearGradient(listOf(Color(0xFF2B4843), Color(0xFF33324C)))), contentAlignment = Alignment.Center) {
        bitmap?.let { Image(it.asImageBitmap(), null, Modifier.fillMaxSize(), contentScale = ContentScale.Crop) }
            ?: Icon(Icons.Rounded.Movie, null, tint = Mint.copy(alpha = .6f), modifier = Modifier.size(25.dp))
    }
}

@Composable
private fun jobStatusText(job: ExportJob): String {
    return when (job.status) {
        JobStatus.PENDING -> stringResource(R.string.waiting)
        JobStatus.RUNNING -> if (job.progress == 0) stringResource(R.string.preparing_export) else stringResource(R.string.exporting, job.progress)
        JobStatus.SAVING -> stringResource(R.string.saving)
        JobStatus.COMPLETED -> stringResource(R.string.completed)
        JobStatus.FAILED -> stringResource(R.string.failed)
        JobStatus.CANCELLED -> stringResource(R.string.cancelled)
    }
}

@Composable
@OptIn(ExperimentalLayoutApi::class)
private fun ExportBar(state: StudioState, queueWarnings: Map<String, Int>, onStart: () -> Unit, onStop: () -> Unit, onPause: () -> Unit, onCancelScheduledPause: () -> Unit, onEditSettings: () -> Unit, onQueue: (String?) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 24.dp, vertical = 10.dp)) {
        if (state.isProcessing) {
            val activeJob = state.active
            Surface(onClick = { onQueue(state.active?.id) }, color = Mint.copy(alpha = .1f), shape = RoundedCornerShape(16.dp)) {
                Row(Modifier.padding(start = 16.dp, top = 5.dp, bottom = 5.dp, end = 5.dp), verticalAlignment = Alignment.CenterVertically) {
                    val indicator = Modifier.size(22.dp)
                    if (activeJob?.status == JobStatus.RUNNING && activeJob.progress > 0) {
                        CircularProgressIndicator(
                            progress = { activeJob.progress.coerceIn(0, 100) / 100f },
                            modifier = indicator,
                            color = Mint,
                            trackColor = Line,
                            strokeWidth = 2.dp,
                        )
                    } else {
                        CircularProgressIndicator(modifier = indicator, color = Mint, strokeWidth = 2.dp)
                    }
                    Spacer(Modifier.width(12.dp))
                    Column(Modifier.weight(1f)) {
                        Text(state.active?.let { jobStatusText(it) } ?: stringResource(R.string.preparing_export), color = Mint, fontSize = 12.sp)
                        Text(state.active?.source?.name.orEmpty(), color = Muted, fontSize = 10.sp, maxLines = 1, overflow = TextOverflow.Ellipsis)
                        if (state.isPaused) Text(stringResource(R.string.pausing_export), color = Muted, fontSize = 11.sp)
                    }
                    if (state.isPaused) {
                        IconButton(onClick = onCancelScheduledPause) {
                            Icon(Icons.AutoMirrored.Rounded.Undo, stringResource(R.string.cancel_scheduled_pause), tint = Mint)
                        }
                    } else if (state.active != null && state.pending.isNotEmpty()) {
                        IconButton(onClick = onPause) {
                            Icon(Icons.Rounded.Pause, stringResource(R.string.pause_export), tint = Mint)
                        }
                    }
                    IconButton(onClick = onStop) { Icon(Icons.Rounded.Stop, stringResource(R.string.stop_queue), tint = Mint, modifier = Modifier.size(22.dp)) }
                }
            }
        } else {
            if (state.isPaused) {
                Text(stringResource(R.string.paused_export_description), color = Muted,
                    style = MaterialTheme.typography.bodySmall, modifier = Modifier.padding(bottom = 8.dp))
            }
            val unavailable = state.pending.firstOrNull { it.id in queueWarnings }
            if (unavailable != null && !state.isImporting) {
                Text(
                    stringResource(
                        queueWarnings.getValue(unavailable.id),
                        unavailable.source.name,
                    ),
                    color = MaterialTheme.colorScheme.error,
                    style = MaterialTheme.typography.bodySmall,
                    maxLines = 3,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(bottom = 4.dp),
                )
                FlowRow(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    TextButton(onClick = onEditSettings) { Text(stringResource(R.string.edit_queue_settings)) }
                    TextButton(onClick = { onQueue(unavailable.id) }) {
                        Text(stringResource(R.string.show_blocking_job))
                    }
                }
            }
            Button(onClick = onStart, enabled = !state.isImporting && unavailable == null, shape = RoundedCornerShape(16.dp), modifier = Modifier.fillMaxWidth().heightIn(min = 54.dp)) {
                Icon(Icons.Rounded.PlayArrow, null, Modifier.size(22.dp))
                Spacer(Modifier.width(8.dp))
                Text(if (state.isPaused) stringResource(R.string.resume_export)
                    else pluralStringResource(R.plurals.start_export, state.pending.size, state.pending.size),
                    fontWeight = FontWeight.Bold)
            }
        }
    }
}

@Composable
@OptIn(ExperimentalLayoutApi::class)
private fun ExportSettingsSheet(
    settings: ExportSettings,
    capabilities: FormatCapabilities,
    targetWarning: Pair<String, Int>?,
    onChange: (ExportSettings) -> Unit,
    onDone: () -> Unit,
) {
    Column(Modifier.fillMaxWidth().navigationBarsPadding().padding(horizontal = 24.dp)) {
        Row(
            Modifier.fillMaxWidth().padding(bottom = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Text(stringResource(R.string.settings), modifier = Modifier.weight(1f), style = MaterialTheme.typography.titleLarge)
            TextButton(onClick = onDone) { Text(stringResource(R.string.done)) }
        }
        HorizontalDivider(color = Line)
        ExportSettingsContent(settings, capabilities, targetWarning, onChange, Modifier.weight(1f, fill = false))
    }
}

@Composable
@OptIn(ExperimentalLayoutApi::class)
private fun ExportSettingsContent(
    settings: ExportSettings,
    capabilities: FormatCapabilities,
    targetWarning: Pair<String, Int>?,
    onChange: (ExportSettings) -> Unit,
    modifier: Modifier,
) {
    Column(
        modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(top = 12.dp, bottom = 24.dp),
        verticalArrangement = Arrangement.spacedBy(18.dp),
    ) {
        Text(stringResource(R.string.settings_description), color = Muted, style = MaterialTheme.typography.bodyMedium)
        FormatSettings(settings, capabilities, onChange)
        if (settings.videoCodec != VideoCodec.COPY && !settings.videoCodec.isEditingCodec) Column(Modifier.selectableGroup(), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Preset.entries.forEach { preset ->
                Surface(
                    modifier = Modifier.clip(RoundedCornerShape(12.dp)).selectable(
                        selected = settings.preset == preset,
                        enabled = presetEnabled(settings, preset),
                        role = Role.RadioButton,
                        onClick = { onChange(settings.copy(preset = preset)) },
                    ),
                    color = if (settings.preset == preset) Mint.copy(alpha = .08f) else PanelRaised,
                    shape = RoundedCornerShape(12.dp), border = BorderStroke(1.dp, if (settings.preset == preset) Mint.copy(alpha = .4f) else Color.Transparent)) {
                    Row(Modifier.fillMaxWidth().padding(horizontal = 13.dp, vertical = 12.dp), verticalAlignment = Alignment.CenterVertically) {
                        Text(stringResource(presetTitle(preset)), style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
                        if (settings.preset == preset) Icon(Icons.Rounded.Check, null, tint = Mint, modifier = Modifier.size(18.dp))
                    }
                }
            }
        }
        if (settings.preset == Preset.TARGET_SIZE) {
            Column {
                var showSizeEntry by rememberSaveable { mutableStateOf(false) }
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(stringResource(R.string.target_size), modifier = Modifier.weight(1f), style = MaterialTheme.typography.titleMedium)
                    TextButton(enabled = !showSizeEntry, onClick = { showSizeEntry = true }) {
                        Text(stringResource(R.string.target_size_value, settings.targetSizeMb), fontWeight = FontWeight.Bold)
                        Spacer(Modifier.width(6.dp))
                        Icon(Icons.Rounded.Edit, stringResource(R.string.edit_target_size), modifier = Modifier.size(16.dp))
                    }
                }
                if (showSizeEntry) {
                    var input by rememberSaveable { mutableStateOf(settings.targetSizeMb.toString()) }
                    val size = input.toIntOrNull()?.takeIf { it in 5..200 }
                    OutlinedTextField(
                        value = input,
                        onValueChange = { if (it.length <= 3 && it.all(Char::isDigit)) input = it },
                        modifier = Modifier.fillMaxWidth(),
                        label = { Text(stringResource(R.string.target_size_range)) },
                        singleLine = true,
                        isError = input.isNotEmpty() && size == null,
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
                    )
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) {
                        TextButton(onClick = { showSizeEntry = false }) { Text(stringResource(R.string.cancel)) }
                        TextButton(enabled = size != null, onClick = {
                            size?.let { onChange(settings.copy(targetSizeMb = it)) }
                            showSizeEntry = false
                        }) { Text(stringResource(R.string.apply)) }
                    }
                } else {
                    Slider(value = settings.targetSizeMb.toFloat().coerceIn(5f, 200f), onValueChange = { onChange(settings.copy(targetSizeMb = it.roundToInt())) }, valueRange = 5f..200f)
                }
                if (targetWarning != null) {
                    val (filename, minimumSize) = targetWarning
                    val fitsSlider = minimumSize <= 200
                    val message = stringResource(
                        if (fitsSlider) R.string.target_minimum_size else R.string.target_minimum_exceeds_limit,
                        filename,
                        minimumSize,
                    )
                    Text(message, color = MaterialTheme.colorScheme.error, style = MaterialTheme.typography.bodySmall)
                    if (fitsSlider) {
                        TextButton(onClick = { onChange(settings.copy(targetSizeMb = minimumSize)) }) {
                            Text(stringResource(R.string.apply_minimum_target_size, minimumSize))
                        }
                    }
                } else {
                    Text(stringResource(R.string.target_size_hint), color = Muted, fontSize = 11.sp, lineHeight = 17.sp)
                }
            }
        }
        if (settings.videoCodec != VideoCodec.COPY) Column {
            Text(stringResource(R.string.resolution), style = MaterialTheme.typography.titleMedium)
            Spacer(Modifier.height(9.dp))
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Resolution.entries.forEach { resolution ->
                    FilterChip(selected = settings.resolution == resolution, enabled = settings.videoCodec != VideoCodec.COPY, onClick = { onChange(settings.copy(resolution = resolution)) },
                        label = { Text(resolutionLabel(resolution)) })
                }
            }
        }
        HorizontalDivider(color = Line)
        Column {
            Text(exportFormatSummary(settings), color = Mint, style = MaterialTheme.typography.titleMedium)
            Spacer(Modifier.height(6.dp))
            Text(stringResource(R.string.format_description), color = Muted, fontSize = 12.sp, lineHeight = 18.sp)
            Spacer(Modifier.height(6.dp))
            Text(stringResource(R.string.encoder_note), color = Muted, fontSize = 11.sp, lineHeight = 17.sp)
        }
    }
}

private fun presetEnabled(settings: ExportSettings, preset: Preset) = settings.videoCodec != VideoCodec.COPY &&
    !settings.videoCodec.isEditingCodec && (preset != Preset.TARGET_SIZE || settings.videoCodec.usesTargetBitrate)

@Composable
private fun FormatSettings(settings: ExportSettings, capabilities: FormatCapabilities, onChange: (ExportSettings) -> Unit) {
    var adjustedForContainer by rememberSaveable { mutableStateOf<OutputContainer?>(null) }
    Column(verticalArrangement = Arrangement.spacedBy(13.dp)) {
        FormatDropdown(stringResource(R.string.container), settings.container, OutputContainer.entries, { it.title },
            { it == OutputContainer.MP4 || (capabilities.softwareAvailable && it.muxer in capabilities.muxers) }) { container ->
            val requested = settings.copy(container = container)
            val normalized = FormatCatalog.settingsForContainer(requested, capabilities)
            adjustedForContainer = if (requested != normalized) container else null
            onChange(normalized)
        }
        if (adjustedForContainer == settings.container) {
            Text(stringResource(R.string.container_settings_adjusted), color = Muted, style = MaterialTheme.typography.bodySmall)
        }
        FormatDropdown(stringResource(R.string.video_codec), settings.videoCodec, FormatCatalog.videoCodecs(settings.container),
            { if (it == VideoCodec.COPY) stringResource(R.string.stream_copy) else it.title },
            { FormatCatalog.available(FormatCatalog.normalize(settings.copy(videoCodec = it, engine = EncodingEngine.AUTO)), capabilities) }) { onChange(settings.copy(videoCodec = it)) }
        Row(
            modifier = Modifier.fillMaxWidth().heightIn(min = 48.dp).toggleable(
                value = settings.removeAudio,
                role = Role.Switch,
                onValueChange = { onChange(settings.copy(removeAudio = it)) },
            ),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(Modifier.weight(1f)) {
                Text(stringResource(R.string.remove_audio), style = MaterialTheme.typography.titleMedium)
                Text(stringResource(R.string.remove_audio_description), color = Muted, fontSize = 11.sp)
            }
            Switch(checked = settings.removeAudio, onCheckedChange = null)
        }
        if (!settings.removeAudio) FormatDropdown(stringResource(R.string.audio_codec), settings.audioCodec, FormatCatalog.audioCodecs(settings.container),
            { if (it == AudioCodec.COPY) stringResource(R.string.stream_copy) else it.title },
            { FormatCatalog.available(settings.copy(audioCodec = it, engine = EncodingEngine.AUTO), capabilities) }) { onChange(settings.copy(audioCodec = it)) }
        FormatDropdown(stringResource(R.string.encoding_engine), settings.engine, EncodingEngine.entries,
            { stringResource(when (it) { EncodingEngine.AUTO -> R.string.engine_auto; EncodingEngine.SYSTEM -> R.string.engine_system; EncodingEngine.SOFTWARE -> R.string.engine_software }) },
            { it == EncodingEngine.AUTO || FormatCatalog.available(settings.copy(engine = it), capabilities) }) { onChange(settings.copy(engine = it)) }
        val formatAvailable = FormatCatalog.available(settings, capabilities)
        if (formatAvailable) {
            val hint = if (FormatCatalog.usesSystem(settings, capabilities)) R.string.system_encoding_hint
                else R.string.software_encoding_hint
            Text(stringResource(hint), color = Muted, fontSize = 11.sp, lineHeight = 17.sp)
        }
        if (settings.videoCodec == VideoCodec.COPY) Text(stringResource(R.string.stream_copy_hint), color = Mint, fontSize = 12.sp, lineHeight = 18.sp)
        else if (settings.videoCodec.isEditingCodec) Text(stringResource(R.string.editing_codec_hint), color = Amber, fontSize = 12.sp, lineHeight = 18.sp)
        if (!capabilities.softwareAvailable) Text(stringResource(R.string.software_unavailable), color = Muted, fontSize = 11.sp, lineHeight = 17.sp)
        if (!formatAvailable) Text(stringResource(R.string.format_unavailable), color = MaterialTheme.colorScheme.error, fontSize = 12.sp)
        HorizontalDivider(color = Line)
    }
}

@Composable
private fun <T> FormatDropdown(label: String, selected: T, options: List<T>, title: @Composable (T) -> String,
    enabled: (T) -> Boolean, onSelect: (T) -> Unit) {
    var expanded by remember { mutableStateOf(false) }
    Column(verticalArrangement = Arrangement.spacedBy(7.dp)) {
        Text(label, style = MaterialTheme.typography.titleMedium)
        Box {
            Surface(onClick = { expanded = true }, color = PanelRaised, shape = RoundedCornerShape(12.dp), border = BorderStroke(1.dp, Line),
                modifier = Modifier.fillMaxWidth().semantics { contentDescription = label }) {
                Row(Modifier.padding(horizontal = 14.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                    Text(title(selected), style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
                    Icon(Icons.Rounded.ExpandMore, null, tint = Mint, modifier = Modifier.size(20.dp))
                }
            }
            DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }, modifier = Modifier.heightIn(max = 350.dp)) {
                options.forEach { option -> DropdownMenuItem(text = { Text(title(option)) }, enabled = enabled(option),
                    onClick = { expanded = false; onSelect(option) },
                    trailingIcon = { if (option == selected) Icon(Icons.Rounded.Check, null, tint = Mint, modifier = Modifier.size(18.dp)) }) }
            }
        }
    }
}

@Composable
private fun AboutSheet() {
    val uriHandler = LocalUriHandler.current
    var showPrivacy by rememberSaveable { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().navigationBarsPadding().padding(horizontal = 24.dp).padding(bottom = 32.dp), verticalArrangement = Arrangement.spacedBy(16.dp)) {
        Icon(painterResource(R.drawable.ic_cine), null, tint = Color.Unspecified, modifier = Modifier.size(48.dp))
        Text(stringResource(R.string.about), style = MaterialTheme.typography.titleLarge)
        Text(stringResource(R.string.about_description, BuildConfig.VERSION_NAME), color = Muted, style = MaterialTheme.typography.bodyMedium)
        OutlinedButton(onClick = { runCatching { uriHandler.openUri("https://github.com/CineEncoder/cine-encoder") } }, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.source_code)) }
        OutlinedButton(onClick = { showPrivacy = true }, modifier = Modifier.fillMaxWidth()) {
            Text(stringResource(R.string.privacy_policy))
        }
    }
    if (showPrivacy) {
        AlertDialog(
            onDismissRequest = { showPrivacy = false },
            title = { Text(stringResource(R.string.privacy_policy)) },
            text = {
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    Text(stringResource(R.string.privacy_policy_text))
                    TextButton(onClick = {
                        runCatching { uriHandler.openUri("https://github.com/CineEncoder/cine-encoder/issues") }
                    }) { Text(stringResource(R.string.privacy_contact)) }
                }
            },
            confirmButton = {
                TextButton(onClick = { showPrivacy = false }) { Text(stringResource(R.string.privacy_close)) }
            },
        )
    }
}

private fun Modifier.borderTop() = drawBehind { drawLine(Line, Offset.Zero, Offset(size.width, 0f), 1.dp.toPx()) }

@Preview(name = "Cine Encoder · Studio", showBackground = true, widthDp = 393, heightDp = 900)
@Composable
private fun StudioPreview() {
    CineTheme { CineApp(StudioState(), {}, {}, {}, {}, {}, {}, {}, {}, {}, { _, _ -> }) }
}
