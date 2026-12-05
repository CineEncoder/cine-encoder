// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.data

import android.content.Context
import android.util.AtomicFile
import org.cineencoder.mobile.model.*
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

class StudioStore(context: Context) {
    private val file = AtomicFile(File(context.filesDir, "studio.json"))

    fun read(): StudioState {
        if (!file.baseFile.exists()) return StudioState()
        val root = JSONObject(file.openRead().bufferedReader().use { it.readText() })
        require(root.getInt("version") == 1) { "Unsupported queue version" }
        val jobs = root.getJSONArray("jobs")
        return StudioState(
            settings = settingsFromJson(root.getJSONObject("settings")),
            isPaused = root.optBoolean("paused"),
            jobs = (0 until jobs.length()).map { index ->
                val entry = jobs.getJSONObject(index)
                val input = entry.getJSONObject("source")
                ExportJob(
                    id = entry.getString("id"),
                    source = SourceVideo(input.getString("uri"), input.getString("name"), input.getLong("size"),
                        input.getLong("duration"), input.getInt("width"), input.getInt("height"), input.optDouble("fps", 30.0).toFloat(),
                        input.optString("videoCodec").takeIf { it.isNotEmpty() }, input.optString("audioCodec").takeIf { it.isNotEmpty() },
                        input.optInt("audioBitrate"), input.optString("colorTransfer").takeIf { it.isNotEmpty() }),
                    settings = settingsFromJson(entry.getJSONObject("settings")),
                    status = JobStatus.valueOf(entry.getString("status")),
                    progress = entry.optInt("progress"),
                    outputUri = if (entry.isNull("output")) null else entry.getString("output"),
                    outputSize = entry.optLong("outputSize"),
                    error = if (entry.isNull("error")) null else entry.getString("error"),
                    createdAt = entry.getLong("created"),
                )
            },
        )
    }

    fun write(state: StudioState) {
        val jobs = JSONArray()
        state.jobs.forEach { job ->
            jobs.put(JSONObject().apply {
                put("id", job.id)
                put("source", JSONObject().apply {
                    put("uri", job.source.uri); put("name", job.source.name); put("size", job.source.size)
                    put("duration", job.source.durationMs); put("width", job.source.width); put("height", job.source.height)
                    put("fps", job.source.frameRate.toDouble())
                    put("videoCodec", job.source.videoCodec.orEmpty()); put("audioCodec", job.source.audioCodec.orEmpty())
                    put("audioBitrate", job.source.audioBitrate); put("colorTransfer", job.source.colorTransfer.orEmpty())
                })
                put("settings", settingsToJson(job.settings)); put("status", job.status.name)
                put("progress", job.progress); put("output", job.outputUri ?: JSONObject.NULL)
                put("outputSize", job.outputSize); put("error", job.error ?: JSONObject.NULL); put("created", job.createdAt)
            })
        }
        val bytes = JSONObject().apply {
            put("version", 1); put("settings", settingsToJson(state.settings)); put("jobs", jobs)
            put("paused", state.isPaused)
        }.toString().toByteArray(Charsets.UTF_8)
        val stream = file.startWrite()
        try {
            stream.write(bytes)
            file.finishWrite(stream)
        } catch (error: Throwable) {
            file.failWrite(stream)
            throw error
        }
    }

    private fun settingsToJson(settings: ExportSettings) = JSONObject().apply {
        put("preset", settings.preset.name); put("resolution", settings.resolution.name)
        put("target", settings.targetSizeMb); put("mute", settings.removeAudio)
        put("container", settings.container.name); put("videoCodec", settings.videoCodec.name)
        put("audioCodec", settings.audioCodec.name); put("engine", settings.engine.name)
    }

    private fun settingsFromJson(json: JSONObject) = ExportSettings(
        Preset.valueOf(json.getString("preset")), Resolution.valueOf(json.getString("resolution")),
        json.getInt("target").coerceIn(1, 2048), json.getBoolean("mute"),
        runCatching { OutputContainer.valueOf(json.getString("container")) }.getOrDefault(OutputContainer.MP4),
        runCatching { VideoCodec.valueOf(json.getString("videoCodec")) }.getOrDefault(VideoCodec.H264),
        runCatching { AudioCodec.valueOf(json.getString("audioCodec")) }.getOrDefault(AudioCodec.AAC),
        runCatching { EncodingEngine.valueOf(json.getString("engine")) }.getOrDefault(EncodingEngine.AUTO),
    )
}
