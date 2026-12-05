// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import android.app.*
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import androidx.media3.common.util.UnstableApi
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.collectLatest
import org.cineencoder.mobile.CineApplication
import org.cineencoder.mobile.MainActivity
import org.cineencoder.mobile.R
import org.cineencoder.mobile.model.JobStatus
import org.cineencoder.mobile.model.StudioState

@UnstableApi
class ExportService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val coordinator get() = (application as CineApplication).coordinator
    private var monitor: Job? = null
    private var wakeLock: PowerManager.WakeLock? = null

    override fun onCreate() {
        super.onCreate()
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.notification_channel), NotificationManager.IMPORTANCE_LOW)
                .apply { setShowBadge(false) },
        )
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_CANCEL -> { coordinator.stopQueue(); return START_NOT_STICKY }
            ACTION_PAUSE -> { coordinator.pauseQueue(); return START_NOT_STICKY }
            ACTION_CANCEL_PAUSE -> {
                coordinator.cancelScheduledPause()
                if (!coordinator.state.value.isProcessing) stopSelf(startId)
                return START_NOT_STICKY
            }
        }
        try {
            val type = if (Build.VERSION.SDK_INT >= 35) ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROCESSING
                else ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC
            ServiceCompat.startForeground(this, NOTIFICATION, notification(coordinator.state.value), type)
            if (wakeLock == null) {
                wakeLock = getSystemService(PowerManager::class.java)
                    .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "CineEncoder:Export")
                    .apply { acquire(6 * 60 * 60 * 1000L) }
            }
            coordinator.startQueue()
            monitor?.cancel()
            monitor = scope.launch {
                coordinator.state.collectLatest { state ->
                    if (state.isProcessing) getSystemService(NotificationManager::class.java).notify(NOTIFICATION, notification(state))
                    else { stopForeground(STOP_FOREGROUND_REMOVE); stopSelf() }
                }
            }
        } catch (error: Exception) {
            Log.e(TAG, "Unable to initialize export foreground service", error)
            val message = getString(R.string.error_service)
            if (coordinator.state.value.isProcessing) coordinator.stopQueue(message)
            else coordinator.onServiceStartRejected()
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
        }
        return START_NOT_STICKY
    }

    private fun notification(state: StudioState): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val cancel = PendingIntent.getService(this, 1, Intent(this, ExportService::class.java).setAction(ACTION_CANCEL), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val job = state.active
        val text = when {
            job?.status == JobStatus.SAVING -> getString(R.string.saving)
            job == null || job.progress == 0 -> getString(R.string.preparing_export)
            else -> getString(R.string.notification_progress, job.source.name, job.progress)
        }
        val builder = NotificationCompat.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_cine)
            .setContentTitle(getString(R.string.notification_title))
            .setContentText(text)
            .setContentIntent(open).setOnlyAlertOnce(true).setOngoing(true).setSilent(true)
            .setProgress(100, job?.progress ?: 0,
                job == null || job.progress == 0 || job.status == JobStatus.SAVING)
        if (state.isPaused) builder.setSubText(getString(R.string.pause_scheduled_notification))
        if (state.isPaused || (job != null && state.pending.isNotEmpty())) {
            val action = if (state.isPaused) ACTION_CANCEL_PAUSE else ACTION_PAUSE
            val label = if (state.isPaused) R.string.cancel_scheduled_pause else R.string.pause_export
            val pauseControl = PendingIntent.getService(this, 2, Intent(this, ExportService::class.java).setAction(action),
                PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
            builder.addAction(0, getString(label), pauseControl)
        }
        return builder.addAction(0, getString(R.string.stop_queue), cancel).build()
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        coordinator.stopQueue(getString(R.string.error_timeout))
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    override fun onDestroy() {
        if (monitor != null && coordinator.state.value.isProcessing)
            coordinator.stopQueue(getString(R.string.error_interrupted))
        scope.cancel()
        wakeLock?.let { if (it.isHeld) it.release() }
        wakeLock = null
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    companion object {
        private const val TAG = "CineExportService"
        private const val CHANNEL = "cine_exports"
        private const val NOTIFICATION = 1001
        private const val ACTION_CANCEL = "org.cineencoder.mobile.CANCEL"
        private const val ACTION_PAUSE = "org.cineencoder.mobile.PAUSE"
        private const val ACTION_CANCEL_PAUSE = "org.cineencoder.mobile.CANCEL_PAUSE"
        fun start(context: Context): Boolean {
            return try {
                ContextCompat.startForegroundService(context, Intent(context, ExportService::class.java))
                true
            } catch (error: Exception) {
                Log.e(TAG, "Unable to request export foreground service", error)
                (context.applicationContext as CineApplication).coordinator.onServiceStartRejected()
                false
            }
        }
    }
}
