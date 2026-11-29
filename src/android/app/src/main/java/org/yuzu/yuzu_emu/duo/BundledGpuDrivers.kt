// SPDX-FileCopyrightText: Copyright 2026 igawa6
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.duo

import android.content.Context
import java.io.File
import org.yuzu.yuzu_emu.NativeLibrary
import org.yuzu.yuzu_emu.utils.GpuDriverHelper
import org.yuzu.yuzu_emu.utils.Log

/**
 * Eden Duo: GPU driver packages shipped inside the APK (assets/gpu_drivers/, put there by the
 * CI build) are copied into the driver manager's storage on an Adreno 722 (Retroid Pocket Duo),
 * so they show up in Settings -> GPU driver manager ready to select. Nothing is activated: the
 * selected driver stays whatever the user chose (the system driver by default).
 *
 * Each package is copied once, by file name. If the user deletes it from the driver manager it
 * is not copied again until a build ships a package with a new file name.
 */
object BundledGpuDrivers {
    private const val ASSET_DIR = "gpu_drivers"
    private const val PREFS = "eden_duo_bundled_gpu_drivers"

    fun installOnce(context: Context) {
        try {
            val bundled = context.assets.list(ASSET_DIR)
                ?.filter { it.endsWith(".zip", ignoreCase = true) }
                .orEmpty()
            if (bundled.isEmpty()) {
                return
            }
            val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            val pending = bundled.filterNot { prefs.getBoolean(it, false) }
            if (pending.isEmpty()) {
                return
            }
            val gpu = try {
                NativeLibrary.getGpuModel()
            } catch (e: Throwable) {
                ""
            }
            if (!(gpu.contains("Adreno", ignoreCase = true) && gpu.contains("722"))) {
                // Not an Adreno 722: these packages are built for it. Don't look again.
                prefs.edit().apply { pending.forEach { putBoolean(it, true) } }.apply()
                return
            }
            GpuDriverHelper.initializeDirectories()
            for (name in pending) {
                val target = File(GpuDriverHelper.driverStoragePath, name)
                if (!target.exists()) {
                    context.assets.open("$ASSET_DIR/$name").use { input ->
                        target.outputStream().use { input.copyTo(it) }
                    }
                }
                if (GpuDriverHelper.getMetadataFromZip(target).name == null) {
                    Log.warning("[BundledGpuDrivers] $name has no driver metadata, removed")
                    target.delete()
                } else {
                    Log.info("[BundledGpuDrivers] added $name to the driver manager")
                }
                prefs.edit().putBoolean(name, true).apply()
            }
        } catch (e: Exception) {
            Log.warning("[BundledGpuDrivers] could not add the bundled drivers: ${e.message}")
        }
    }
}
