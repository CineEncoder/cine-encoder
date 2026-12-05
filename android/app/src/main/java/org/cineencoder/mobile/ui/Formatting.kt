// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.ui

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import org.cineencoder.mobile.R
import java.util.Locale

@Composable
fun formatBytes(bytes: Long): String = when {
    bytes < 1024 -> stringResource(R.string.file_size_bytes, bytes)
    bytes < 1024 * 1024 -> stringResource(R.string.file_size_kb, bytes / 1024.0)
    bytes < 1024L * 1024 * 1024 -> stringResource(R.string.file_size_mb, bytes / (1024.0 * 1024))
    else -> stringResource(R.string.file_size_gb, bytes / (1024.0 * 1024 * 1024))
}

fun formatDuration(milliseconds: Long): String {
    val seconds = milliseconds / 1000
    return if (seconds >= 3600) String.format(Locale.ROOT, "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60)
    else String.format(Locale.ROOT, "%d:%02d", seconds / 60, seconds % 60)
}
