// SPDX-FileCopyrightText: Copyright 2026 igawa6
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.duo

import android.content.Context
import java.io.File
import org.yuzu.yuzu_emu.NativeLibrary
import org.yuzu.yuzu_emu.features.settings.model.StringSetting
import org.yuzu.yuzu_emu.utils.GpuDriverHelper
import org.yuzu.yuzu_emu.utils.Log
import org.yuzu.yuzu_emu.utils.NativeConfig

/**
 * Eden Duo: GPU driver packages shipped inside the APK (assets/gpu_drivers/, put there by the
 * CI build) are copied into the driver manager's storage on an Adreno 722 (Retroid Pocket Duo),
 * and the package named in gpu_drivers/default.txt becomes the active GPU driver the first time it
 * arrives. The other packages are only listed. Choosing another driver (or the system driver)
 * afterwards sticks: a package is handled once, by file name, so only a build whose default has
 * a new file name selects again. Without default.txt, the first new standard package is chosen.
 */
object BundledGpuDrivers {
    private const val ASSET_DIR = "gpu_drivers"
    private const val PREFS = "eden_duo_bundled_gpu_drivers"
    private const val DEFAULT_FILE = "default.txt"

    /** A standard package name ends in its version: "Turnip-Duo-v7.7.zip", not "...-v7.7-lrz.zip". */
    private val STANDARD_PACKAGE = Regex(".*-v[0-9][0-9.]*\\.zip", RegexOption.IGNORE_CASE)

    fun installOnce(context: Context) {
        try {
            // Standard build first: a release also carries variant zips ("-p1" clock boost,
            // "-lrz" experimental, ...), named "<base>-v<version>-<variant>.zip", which sort before
            // the standard "<base>-v<version>.zip" by name but are only for A/B comparison.
            val bundled = context.assets.list(ASSET_DIR)
                ?.filter { it.endsWith(".zip", ignoreCase = true) }
                ?.sortedWith(compareBy({ !STANDARD_PACKAGE.matches(it) }, { it }))
                .orEmpty()
            if (bundled.isEmpty()) {
                return
            }
            val defaultName = try {
                context.assets.open("$ASSET_DIR/$DEFAULT_FILE").bufferedReader()
                    .use { it.readText().trim() }.ifEmpty { null }
            } catch (e: Exception) {
                null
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
            var selected = false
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
                    val isDefault = if (defaultName != null) {
                        name == defaultName
                    } else {
                        STANDARD_PACKAGE.matches(name)
                    }
                    if (!selected && isDefault) {
                        selected = select(target)
                    }
                }
                prefs.edit().putBoolean(name, true).apply()
            }
        } catch (e: Exception) {
            Log.warning("[BundledGpuDrivers] could not add the bundled drivers: ${e.message}")
        }
    }

    /** Makes [driver] the global GPU driver, as picking it in the driver manager does. */
    private fun select(driver: File): Boolean {
        NativeConfig.setString(StringSetting.DRIVER_PATH.key, driver.path)
        NativeConfig.saveGlobalConfig()
        val installed = GpuDriverHelper.installCustomDriver(driver)
        if (!installed) {
            // Unusable package: fall back to the system driver rather than a broken path.
            NativeConfig.setString(StringSetting.DRIVER_PATH.key, "")
            NativeConfig.saveGlobalConfig()
        }
        Log.info("[BundledGpuDrivers] ${driver.name} " +
            if (installed) "selected as the GPU driver" else "could not be installed")
        return installed
    }
}
