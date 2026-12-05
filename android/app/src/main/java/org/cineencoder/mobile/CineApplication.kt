// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile

import android.app.Application
import org.cineencoder.mobile.export.ExportCoordinator

@androidx.annotation.OptIn(androidx.media3.common.util.UnstableApi::class)
class CineApplication : Application() {
    val coordinator by lazy { ExportCoordinator(this) }
}
