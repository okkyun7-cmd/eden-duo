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
 * Only an explicit "off" is exported. When the switch is on, nothing is touched, so a value the
 * user set in Freedreno Settings still applies.
 */
object TurnipEnv {
    private const val TEXFAST = "TU_Z_TEXFAST"

    fun apply() {
        try {
            if (!NativeConfig.getBoolean(BooleanSetting.TURNIP_TEXFAST.key, true)) {
                Os.setenv(TEXFAST, "0", true)
                Log.info("[TurnipEnv] $TEXFAST=0 (texfast off)")
            }
        } catch (e: Exception) {
            Log.warning("[TurnipEnv] could not set $TEXFAST: ${e.message}")
        }
    }
}
