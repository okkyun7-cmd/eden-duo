// SPDX-FileCopyrightText: Copyright 2026 igawa6
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.duo

import android.system.Os
import org.yuzu.yuzu_emu.features.settings.model.BooleanSetting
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
        // Turnip Duo v7.14+ (both builds): one flush for pass-start clears. Off -> TU_Z_BATCH_CLEARS=0.
        Switch(BooleanSetting.TURNIP_BATCH_CLEARS, "TU_Z_BATCH_CLEARS", true, "0"),
        // Turnip Duo v7.12+ -mixed: LRZ in more sysmem passes, experimental. On -> TU_Z_MIXED_LRZ=1.
        Switch(BooleanSetting.TURNIP_MIXED_LRZ, "TU_Z_MIXED_LRZ", false, "1"),
        // Turnip Duo v7.15+: skip identical vertex-buffer binds. Off -> TU_VB_DEDUP=0.
        Switch(BooleanSetting.TURNIP_VB_DEDUP, "TU_VB_DEDUP", true, "0"),
        // Turnip Duo v7.7+: Turnip-Z mutable UBWC (29) and its BGRA swap (33/37) belong together,
        // so one switch turns both off: TU_Z_MUTABLE=0 and TU_Z_BGRA_SWAP=0 (upstream behaviour).
        Switch(BooleanSetting.TURNIP_MUTABLE_BGRA, "TU_Z_MUTABLE", true, "0"),
        Switch(BooleanSetting.TURNIP_MUTABLE_BGRA, "TU_Z_BGRA_SWAP", true, "0")
    )

    fun apply() {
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
}
