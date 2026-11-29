// SPDX-FileCopyrightText: Copyright 2026 igawa6
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.duo

import android.content.Context
import android.os.Build
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import org.yuzu.yuzu_emu.NativeLibrary
import org.yuzu.yuzu_emu.features.settings.model.BooleanSetting
import org.yuzu.yuzu_emu.features.settings.model.IntSetting
import org.yuzu.yuzu_emu.utils.Log
import org.yuzu.yuzu_emu.utils.NativeConfig

/**
 * Eden Duo: one-time global defaults for the Retroid Pocket Duo (Dragonwing Q-7790, Adreno 722,
 * LPDDR4X). Applied once per install (every value can be changed afterwards), never per game,
 * and only when the GPU renderer reports an Adreno 722.
 *
 *  - Handheld mode, resolution 1x: the Switch's own 720p handheld target.
 *  - CPU backend NCE: native code execution, far cheaper than the JIT on an ARMv8.2+ host.
 *  - Asynchronous shaders on: shader-compile stutter is the Duo's most visible problem.
 *  - Reactive flushing off (the Android default, pinned).
 *  - GPU mode stays Fast: the only other mode, Accurate, costs too much on this GPU; set it per
 *    game where a title needs it.
 *
 * The bundled Turnip driver is selected separately by [BundledGpuDrivers].
 */
object DuoDeviceProfile {
    private const val KEY_CHECKED = "eden_duo_rp_duo_profile_v2"

    // Settings::ResolutionSetup::Res1X and Settings::CpuBackend::Nce (common/settings_enums.h).
    private const val RESOLUTION_1X = 3
    private const val CPU_BACKEND_NCE = 1

    fun applyOnce(context: Context) {
        val prefs = PreferenceManager.getDefaultSharedPreferences(context)
        if (prefs.getBoolean(KEY_CHECKED, false)) {
            return
        }
        try {
            if (isAdreno722()) {
                NativeConfig.setBoolean(BooleanSetting.USE_DOCKED_MODE.key, false)
                NativeConfig.setInt(IntSetting.RENDERER_RESOLUTION.key, RESOLUTION_1X)
                NativeConfig.setInt(IntSetting.CPU_BACKEND.key, CPU_BACKEND_NCE)
                NativeConfig.setBoolean(BooleanSetting.RENDERER_ASYNCHRONOUS_SHADERS.key, true)
                NativeConfig.setBoolean(BooleanSetting.RENDERER_REACTIVE_FLUSHING.key, false)
                NativeConfig.saveGlobalConfig()
                Log.info(
                    "[DuoDeviceProfile] Adreno 722: handheld, 1x, NCE, async shaders on, " +
                        "reactive flushing off"
                )
            }
        } catch (e: Exception) {
            Log.warning("[DuoDeviceProfile] could not apply the device profile: ${e.message}")
        }
        // Checked once either way: the GPU probe creates a Vulkan instance, not worth every start.
        prefs.edit { putBoolean(KEY_CHECKED, true) }
    }

    /** True when the Vulkan renderer name is an Adreno 722 ("Adreno (TM) 722"). */
    fun isAdreno722(): Boolean {
        val gpu = try {
            NativeLibrary.getGpuModel()
        } catch (e: Throwable) {
            ""
        }
        val detected = gpu.contains("Adreno", ignoreCase = true) && gpu.contains("722")
        Log.info(
            "[DuoDeviceProfile] maker=\"${Build.MANUFACTURER}/${Build.BRAND}\" " +
                "model=\"${Build.MODEL}\" gpu=\"$gpu\" -> ${if (detected) "Adreno 722" else "other"}"
        )
        return detected
    }
}
