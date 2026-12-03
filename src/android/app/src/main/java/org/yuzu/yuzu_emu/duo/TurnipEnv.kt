// SPDX-FileCopyrightText: Copyright 2026 igawa6
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.duo

import android.system.Os
import org.yuzu.yuzu_emu.features.settings.model.BooleanSetting
import org.yuzu.yuzu_emu.utils.DirectoryInitialization
import org.yuzu.yuzu_emu.utils.Log
import org.yuzu.yuzu_emu.utils.NativeConfig

/**
 * Eden Duo: environment variables for the Turnip Duo driver that Eden exposes as plain settings.
 * Turnip reads them once per process (DEBUG_GET_ONCE), so they are exported at app start and a
 * change takes effect after the app is restarted.
 *
 * Only a value that differs from the driver default is exported. When a switch is at its default,
 * nothing is touched, so a value the user set in Freedreno Settings still applies.
 */
object TurnipEnv {
    /** A switch, the variable it controls, its driver default, and the value to export otherwise. */
    private class Switch(
        val setting: BooleanSetting,
        val variable: String,
        val driverDefault: Boolean,
        val exportValue: String
    )

    private val switches = listOf(
        // Turnip Duo v7.6+: texfast (no anisotropy, nearest mip, +LOD bias). Off -> TU_Z_TEXFAST=0.
        Switch(BooleanSetting.TURNIP_TEXFAST, "TU_Z_TEXFAST", true, "0"),
        // Turnip Duo -mixed: A722 GMEM/sysmem rules. Off -> TU_Z_MIXED=0 (autotune alone).
        Switch(BooleanSetting.TURNIP_MIXED_RULES, "TU_Z_MIXED", true, "0"),
        // Turnip Duo v7.11+ -mixed: one flush for pass-start clears. Off -> TU_Z_BATCH_CLEARS=0.
        Switch(BooleanSetting.TURNIP_BATCH_CLEARS, "TU_Z_BATCH_CLEARS", true, "0"),
        // Turnip Duo v7.12+ -mixed: LRZ in more sysmem passes, experimental. On -> TU_Z_MIXED_LRZ=1.
        Switch(BooleanSetting.TURNIP_MIXED_LRZ, "TU_Z_MIXED_LRZ", false, "1")
    )

    fun apply() {
        applyAutoTuneSmall()
        applyAutotuneLog()
        for (s in switches) {
            try {
                // Global-only settings: always read the global value (needsGlobal = true).
                if (NativeConfig.getBoolean(s.setting.key, true) != s.driverDefault) {
                    Os.setenv(s.variable, s.exportValue, true)
                    Log.info("[TurnipEnv] ${s.variable}=${s.exportValue}")
                }
            } catch (e: Exception) {
                Log.warning("[TurnipEnv] could not set ${s.variable}: ${e.message}")
            }
        }
    }

    /**
     * Turnip Duo v7.29+ -auto defaults the A722 autotuner to SETTLE only. The switch restores
     * ARMSX2's TUNE_SMALL + SETTLE, and only for an -auto driver: on -mixed the same variable would
     * turn TUNE_SMALL on in its own chooser too.
     */
    private fun applyAutoTuneSmall() {
        try {
            if (!NativeConfig.getBoolean(BooleanSetting.TURNIP_AUTO_TUNE_SMALL.key, true)) return
            val driver = java.io.File(NativeConfig.getString("driver_path", true)).name
            if (!driver.contains("-auto", ignoreCase = true)) {
                Log.info("[TurnipEnv] small pass tuning is on but the driver ($driver) is not -auto")
                return
            }
            Os.setenv("TU_AUTOTUNE_FLAGS", "tune_small,settle", true)
            Log.info("[TurnipEnv] TU_AUTOTUNE_FLAGS=tune_small,settle")
        } catch (e: Exception) {
            Log.warning("[TurnipEnv] could not set TU_AUTOTUNE_FLAGS: ${e.message}")
        }
    }

    const val AUTOTUNE_LOG_NAME = "turnip_autotune.log"

    /**
     * Turnip Duo v7.26+ -auto: TU_AUTOTUNE_LOG=<file> appends one line per render pass (GMEM or
     * sysmem, who decided and why, draws, bins, bandwidth terms). The file is emptied at app start,
     * so it holds the games played since then. Only for an -auto driver.
     */
    private fun applyAutotuneLog() {
        try {
            if (!NativeConfig.getBoolean(BooleanSetting.TURNIP_AUTOTUNE_LOG.key, true)) return
            val driver = java.io.File(NativeConfig.getString("driver_path", true)).name
            if (!driver.contains("-auto", ignoreCase = true)) {
                Log.info("[TurnipEnv] autotune log is on but the driver ($driver) is not -auto")
                return
            }
            val dir = java.io.File(DirectoryInitialization.userDirectory, "log")
            dir.mkdirs()
            val file = java.io.File(dir, AUTOTUNE_LOG_NAME)
            file.writeText("")
            Os.setenv("TU_AUTOTUNE_LOG", file.absolutePath, true)
            Log.info("[TurnipEnv] TU_AUTOTUNE_LOG=${file.absolutePath}")
        } catch (e: Exception) {
            Log.warning("[TurnipEnv] could not set TU_AUTOTUNE_LOG: ${e.message}")
        }
    }
}
