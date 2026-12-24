// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import android.net.Uri
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import org.yuzu.yuzu_emu.NativeLibrary
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.YuzuApplication
import java.io.File

object LosslessScalingHelper {
    const val RESULT_OK = 0
    const val RESULT_NOT_INSTALLED = 1

    private val _statusText = MutableStateFlow("")
    val statusText: StateFlow<String> = _statusText.asStateFlow()

    private var installed: Boolean? = null
    private var gpuSupported: Boolean? = null

    fun isInstalled(): Boolean = installed ?: refreshStatus()

    fun isSupportedByGpu(): Boolean {
        val cached = gpuSupported
        if (cached != null) {
            return cached
        }
        val result = NativeLibrary.supportsFrameGeneration()
        gpuSupported = result
        return result
    }

    private fun nameFile(destination: File): File =
        File(destination.parentFile, "lossless-name.txt")

    private fun resolveDisplayName(source: Uri, fallback: String): String {
        val raw = runCatching { FileUtil.getFilename(source) }.getOrNull()
            ?.takeIf { it.isNotBlank() }
            ?: source.lastPathSegment
                ?.substringAfterLast('/')
                ?.substringAfterLast(':')
                ?.takeIf { it.isNotBlank() }
        return raw?.trim() ?: fallback
    }

    fun selectedDllName(): String? {
        val destination = File(NativeLibrary.getLosslessDllPath())
        if (!destination.isFile) {
            return null
        }
        val stored = runCatching {
            val f = nameFile(destination)
            if (f.isFile) f.readText().lineSequence().firstOrNull()?.trim() else null
        }.getOrNull()
        if (!stored.isNullOrBlank()) {
            return stored
        }
        return "${destination.name} (${destination.length() / 1024} KB)"
    }

    fun refreshStatus(): Boolean {
        val result = NativeLibrary.validateLosslessDll() == RESULT_OK
        installed = result

        val context = YuzuApplication.appContext
        _statusText.value = if (result) {
            val label = context.getString(R.string.lossless_scaling_installed)
            val name = selectedDllName()
            if (name != null) "$label · $name" else label
        } else {
            context.getString(R.string.lossless_scaling_not_installed)
        }
        return result
    }

    fun install(source: Uri): Int {
        val destination = File(NativeLibrary.getLosslessDllPath())
        val dir = destination.parentFile
        dir?.mkdirs()

        val displayName = resolveDisplayName(source, destination.name)

        // Keep strictly one DLL file inside the internal lossless folder
        dir?.listFiles { f ->
            f.isFile && f.name.endsWith(".dll", ignoreCase = true)
        }?.forEach { it.delete() }
        nameFile(destination).delete()

        val copied = FileUtil.copyUriToInternalStorage(
            source,
            destination.parent!!,
            destination.name
        )
        if (copied == null) {
            refreshStatus()
            return RESULT_NOT_INSTALLED
        }

        val result = NativeLibrary.prepareLosslessDll()
        if (result != RESULT_OK) {
            NativeLibrary.removeLosslessDll()
            nameFile(destination).delete()
        } else {
            runCatching { nameFile(destination).writeText(displayName) }
        }
        refreshStatus()
        return result
    }

    fun remove(): Boolean {
        val destination = File(NativeLibrary.getLosslessDllPath())
        nameFile(destination).delete()
        val removed = NativeLibrary.removeLosslessDll()
        refreshStatus()
        return removed
    }
}
