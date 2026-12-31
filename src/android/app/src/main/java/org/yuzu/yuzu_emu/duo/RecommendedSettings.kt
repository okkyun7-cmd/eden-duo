// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.duo

import android.content.Context
import android.widget.Toast
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import org.yuzu.yuzu_emu.R
import org.yuzu.yuzu_emu.features.settings.model.BooleanSetting
import org.yuzu.yuzu_emu.features.settings.model.IntSetting
import org.yuzu.yuzu_emu.model.Game
import org.yuzu.yuzu_emu.utils.NativeConfig

/**
 * Eden Duo: "Apply recommended settings" under Graphics > experimental options.
 *
 * Global settings: every experimental option goes back to its default, and GPU Unswizzle is on
 * with its default sizes (on by default since it took UnswizzleTexture in Batman: Arkham City
 * from 13.2% to 0.55% of the CPU time).
 * Per-game settings: the experimental options listed for that title get the values measured on
 * the Retroid Pocket Duo, the other experimental options follow the global settings again, and a
 * few non-experimental settings listed for the title (GPU accuracy, resolution, asynchronous
 * shaders, CPU clock, audio output engine) are set too. Options that exist only globally are left
 * alone per game.
 */
object RecommendedSettings {
    /** The experimental options, as listed under the turnip_experiments header. */
    private val experimental = listOf(
        BooleanSetting.TURNIP_EXP_QUERY_SYNC,
        BooleanSetting.TURNIP_EXP_CONDITIONAL_RENDERING,
        BooleanSetting.TURNIP_EXP_TIMELINE_SEMAPHORE,
        BooleanSetting.EXP_GPU_THREAD_PERFORMANCE_CORES,
        BooleanSetting.EXP_PRIME_CORE_ISOLATION,
        BooleanSetting.TURNIP_TEXFAST,
        BooleanSetting.TURNIP_MIXED_RULES,
        BooleanSetting.TURNIP_BATCH_CLEARS,
        BooleanSetting.TURNIP_MIXED_LRZ,
        BooleanSetting.TURNIP_AUTO_TUNE_SMALL,
        BooleanSetting.TURNIP_GENERIC_CLEAR_COST,
        BooleanSetting.TURNIP_FLUSH_ALL,
        BooleanSetting.TURNIP_AUTOTUNE_LOG,
        BooleanSetting.NCE_VOLATILE_PAGES,
        BooleanSetting.CORE_TIMING_LAZY_WAKE,
        BooleanSetting.CPU_IDLE_SPIN,
        BooleanSetting.VULKAN_LAZY_WORKER_WAKE,
        BooleanSetting.HOST_TIMING_HIGH_PRIORITY,
        BooleanSetting.VULKAN_FEEDBACK_LOOP_SYSMEM
    )

    private val experimentalInts = listOf(
        IntSetting.PRESENT_FPS_CAP
    )

    /** GPU Unswizzle's size options, back to their defaults with the global recommendation. */
    private val unswizzleSizes = listOf(
        IntSetting.GPU_UNSWIZZLE_TEXTURE_SIZE,
        IntSetting.GPU_UNSWIZZLE_STREAM_SIZE,
        IntSetting.GPU_UNSWIZZLE_CHUNK_SIZE
    )

    private class Preset(
        val nameId: Int,
        val booleans: Map<BooleanSetting, Boolean>,
        val ints: Map<IntSetting, Int> = emptyMap()
    )

    // GpuAccuracy: 0 = Low (Fast), 1 = High (Accurate). ResolutionSetup: 3 = Res1X.
    // CpuClock: 0 = Normal. AudioEngine: 1 = Cubeb.
    private const val ACCURACY_FAST = 0
    private const val RESOLUTION_1X = 3
    private const val CPU_CLOCK_NORMAL = 0
    private const val AUDIO_ENGINE_CUBEB = 1

    private val presets = mapOf(
        // The Legend of Zelda: Breath of the Wild: spin off (+1.4 fps), clear cost (+2 fps),
        // feedback-loop passes in sysmem (shrine fog), 1x resolution (shrine fog), Fast accuracy.
        "01007EF00011E000" to Preset(
            R.string.recommended_game_botw,
            mapOf(
                BooleanSetting.CPU_IDLE_SPIN to false,
                BooleanSetting.TURNIP_GENERIC_CLEAR_COST to true,
                BooleanSetting.VULKAN_LAZY_WORKER_WAKE to true,
                BooleanSetting.VULKAN_FEEDBACK_LOOP_SYSMEM to true,
                BooleanSetting.TURNIP_FLUSH_ALL to false,
                BooleanSetting.HOST_TIMING_HIGH_PRIORITY to false
            ),
            mapOf(
                IntSetting.RENDERER_ACCURACY to ACCURACY_FAST,
                IntSetting.RENDERER_RESOLUTION to RESOLUTION_1X
            )
        ),
        // The Elder Scrolls V: Skyrim: every big core busy; HostTiming at the cores' priority
        // (+5 fps, 50 ms frames 9 -> 1), no spin.
        "01000A10041EA000" to Preset(
            R.string.recommended_game_skyrim,
            mapOf(
                BooleanSetting.HOST_TIMING_HIGH_PRIORITY to true,
                BooleanSetting.CPU_IDLE_SPIN to false,
                BooleanSetting.TURNIP_GENERIC_CLEAR_COST to true,
                BooleanSetting.VULKAN_LAZY_WORKER_WAKE to true,
                BooleanSetting.VULKAN_FEEDBACK_LOOP_SYSMEM to true,
                BooleanSetting.TURNIP_FLUSH_ALL to false
            ),
            mapOf(IntSetting.RENDERER_ACCURACY to ACCURACY_FAST)
        ),
        // Yo-kai Watch 4: spin on (frame rate up with spin and lazy worker wake).
        "010086C00AF7C000" to Preset(
            R.string.recommended_game_ykw4,
            mapOf(
                BooleanSetting.CPU_IDLE_SPIN to true,
                BooleanSetting.VULKAN_LAZY_WORKER_WAKE to true,
                BooleanSetting.TURNIP_GENERIC_CLEAR_COST to true,
                BooleanSetting.VULKAN_FEEDBACK_LOOP_SYSMEM to true,
                BooleanSetting.TURNIP_FLUSH_ALL to false,
                BooleanSetting.HOST_TIMING_HIGH_PRIORITY to false
            )
        ),
        // Dark Souls Remastered: spin on (9 -> 22.6 fps after the Poll fix), asynchronous
        // shaders off (surfaces vanished while their shaders compiled).
        "01004AB00A260000" to Preset(
            R.string.recommended_game_dsr,
            mapOf(
                BooleanSetting.CPU_IDLE_SPIN to true,
                BooleanSetting.VULKAN_LAZY_WORKER_WAKE to true,
                BooleanSetting.TURNIP_GENERIC_CLEAR_COST to true,
                BooleanSetting.VULKAN_FEEDBACK_LOOP_SYSMEM to true,
                BooleanSetting.TURNIP_FLUSH_ALL to false,
                BooleanSetting.RENDERER_ASYNCHRONOUS_SHADERS to false
            )
        ),
        // Batman: Arkham City: hangs at start unless the CPU clock is Normal and the audio output
        // engine is cubeb. Experimental options follow the global settings.
        "01003F00163CE000" to Preset(
            R.string.recommended_game_batman_ac,
            emptyMap(),
            mapOf(
                IntSetting.FAST_CPU_TIME to CPU_CLOCK_NORMAL,
                IntSetting.AUDIO_OUTPUT_ENGINE to AUDIO_ENGINE_CUBEB
            )
        )
    )

    /** Summary line shown under the row. */
    fun description(context: Context, game: Game?): String {
        if (game == null) {
            return context.getString(R.string.recommended_settings_global_description)
        }
        val preset = presets[game.programIdHex.uppercase()]
        return if (preset != null) {
            context.getString(
                R.string.recommended_settings_game_description,
                context.getString(preset.nameId)
            )
        } else {
            context.getString(R.string.recommended_settings_no_preset_description)
        }
    }

    /** Asks first, then applies; [onApplied] reloads the settings list. */
    fun confirmAndApply(context: Context, game: Game?, onApplied: () -> Unit) {
        MaterialAlertDialogBuilder(context)
            .setTitle(R.string.recommended_settings)
            .setMessage(description(context, game))
            .setPositiveButton(R.string.recommended_settings_apply) { _, _ ->
                apply(game)
                Toast.makeText(context, R.string.recommended_settings_done, Toast.LENGTH_SHORT)
                    .show()
                onApplied()
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun apply(game: Game?) {
        if (game == null || !NativeConfig.isPerGameConfigLoaded()) {
            for (setting in experimental) {
                setting.setBoolean(setting.defaultValue)
            }
            for (setting in experimentalInts) {
                setting.setInt(setting.defaultValue)
            }
            BooleanSetting.GPU_UNSWIZZLE_ENABLED.setBoolean(true)
            for (setting in unswizzleSizes) {
                setting.setInt(setting.defaultValue)
            }
            return
        }
        val preset = presets[game.programIdHex.uppercase()]
        for (setting in experimental) {
            if (!setting.isSwitchable) {
                continue
            }
            val value = preset?.booleans?.get(setting)
            if (value != null) {
                setting.setBoolean(value)
            } else {
                setting.global = true
            }
        }
        for (setting in experimentalInts) {
            if (!setting.isSwitchable) {
                continue
            }
            val value = preset?.ints?.get(setting)
            if (value != null) {
                setting.setInt(value)
            } else {
                setting.global = true
            }
        }
        if (preset == null) {
            return
        }
        for ((setting, value) in preset.booleans) {
            if (setting !in experimental) {
                setting.setBoolean(value)
            }
        }
        for ((setting, value) in preset.ints) {
            setting.setInt(value)
        }
    }
}
