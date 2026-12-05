// SPDX-License-Identifier: GPL-3.0-or-later
package org.cineencoder.mobile.export

import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

class AndroidNativePackagingTest {
    private data class Segment(val type: Int, val offset: Long, val address: Long, val size: Long, val alignment: Long)
    private class Elf(file: File) {
        val bytes = file.readBytes()
        val buffer = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val machine = buffer.getShort(18).toInt()
        val segments: List<Segment>
        init {
            require(bytes.take(5) == listOf<Byte>(0x7f, 0x45, 0x4c, 0x46, 2)) { "Expected a 64-bit ELF" }
            val position = buffer.getLong(32).toInt()
            val stride = buffer.getShort(54).toInt()
            segments = (0 until buffer.getShort(56).toInt()).map { index ->
                val start = position + index * stride
                Segment(buffer.getInt(start), buffer.getLong(start + 8), buffer.getLong(start + 16), buffer.getLong(start + 32), buffer.getLong(start + 48))
            }
        }
        fun string(offset: Long): String {
            var end = offset.toInt()
            while (bytes[end] != 0.toByte()) end++
            return bytes.copyOfRange(offset.toInt(), end).toString(Charsets.UTF_8)
        }
        fun needed(): List<String> {
            val dynamic = segments.firstOrNull { it.type == 2 } ?: return emptyList()
            val entries = mutableListOf<Pair<Long, Long>>()
            var offset = dynamic.offset
            while (offset < dynamic.offset + dynamic.size) {
                val tag = buffer.getLong(offset.toInt())
                if (tag == 0L) break
                entries += tag to buffer.getLong(offset.toInt() + 8)
                offset += 16
            }
            val strings = entries.first { it.first == 5L }.second
            val load = segments.first { it.type == 1 && strings >= it.address && strings < it.address + it.size }
            val base = strings - load.address + load.offset
            return entries.filter { it.first == 1L }.map { string(base + it.second) }
        }
    }

    @Test fun `Android programs have the correct interpreter and all non-system dependencies`() {
        val platform = setOf("libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so", "libmediandk.so",
            "libOpenSLES.so", "libvulkan.so", "libjnigraphics.so", "libGLESv2.so", "libEGL.so",
            "libcamera2ndk.so", "libnativewindow.so", "libaaudio.so")
        for ((abi, machine) in listOf("arm64-v8a" to 183, "x86_64" to 62)) {
            val directory = File("build/generated/ffmpegJni/$abi")
            val files = directory.listFiles()?.filter { it.extension == "so" }.orEmpty()
            assertTrue("No FFmpeg libraries for $abi", files.isNotEmpty())
            for (file in files) {
                val elf = Elf(file)
                assertEquals(file.name, machine, elf.machine)
                elf.needed().forEach { needed -> assertTrue("${file.name} needs missing $needed ($abi)", needed in platform || File(directory, needed).isFile) }
                if (file.name.startsWith("libcine_")) {
                    val interpreter = elf.segments.first { it.type == 3 }
                    assertEquals("/system/bin/linker64", elf.string(interpreter.offset))
                }
                elf.segments.filter { it.type == 1 }.forEach { assertTrue("${file.name} is not 16 KB aligned", it.alignment >= 16384) }
            }
        }
    }
}
