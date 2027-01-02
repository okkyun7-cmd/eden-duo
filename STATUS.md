# Eden Duo Fork — Status

- **Updated**: 2027-01-02 10:12
- **Active Branch**: `main`
- **Verified HEAD**: `2ef4223` (code identical to `afdbbdf`, CI 3-driver bundling updated on top of `226b561`)
- **Verified APK**: `EdenDuo-v1.4.1-duo-565d55a-v761.apk` (`31,549,795 B`, SHA-256 `6ee30b2f1f3cab53d9733881533d7c062505960a7437dcb2af0b22255e1c97c6`, signed with `debug.keystore` matching CI, bundled Turnip `v7.61` 3-driver set `base`/`-auto`/`-cool` with default `-cool`, archived in `SD\APKs\` and `<USB>\APKs\`)

## 3-Driver Turnip Duo `v7.61` Bundling & Build-Speed Rule (`2ef4223`, 2027-01-02)
- **`.github/workflows/build-android.yml` & Local Incremental Build**: Updated bundled Turnip driver set to strictly our 3 `okkyun7-cmd/turnip-duo` packages (**`base`**, **`-auto`**, **`-cool` (default)**; removed legacy `sherft2607`/`faux123`/`-mixed`).
- **Verified Live on RP Duo**: Installed `EdenDuo-v1.4.1-duo-565d55a-v761.apk` via `adb install -r`; `BundledGpuDrivers` auto-copied all 3 `v7.61` zips and auto-selected `driver_path = .../Turnip-Duo-v7.61-cool.zip`. Archived in `SD\APKs\` and `<USB>\APKs\` (replacing `afdbbdf-v758`).
- **Build-Speed Guardrail (Future Eden Work)**:
  1. Put future Duo-only settings in a dedicated header (e.g., `duo_settings.h`) included only by the few files that use them, instead of `src/common/settings.h`, to avoid triggering 200+ file recompiles & ccache misses.
  2. For driver-only (`assets/gpu_drivers/`) updates with zero C++/Kotlin edits, consider adding an `-AssetsRepack` fast mode to `eden-duo-build.ps1` (ZIP swap + `zipalign` + `apksigner`, ~5 s vs ~7 min full Gradle/R8).

## Latest Verified Changes (`b9c1226` + `afdbbdf`, 2027-01-01)
- **Fix Adreno LRZ Kills on Pass-Start Clears (2 commits)**:
  1. `b9c1226` (`vk_render_pass_cache.{h,cpp}`, `vk_texture_cache.{h,cpp}`, `vk_scheduler.{h,cpp}`, `vk_rasterizer.cpp`): Split combined D24S8 deferred clear load ops into independent `depth_clear` (hash bit 33, `variant_key` bit 16) and `stencil_clear` (hash bit 36, `variant_key` bit 18), setting `VkAttachmentDescription::loadOp` and `stencilLoadOp` separately so depth-only clears use `LOAD_OP_CLEAR` + `stencilLoadOp LOAD` instead of `vkCmdClearAttachments`, and guarding MSAA `depth_stencil_discard` behind clearing all present aspects.
  2. `afdbbdf` (`vk_scheduler.{h,cpp}`, `vk_rasterizer.cpp`): Added `Scheduler::IsRenderPassActiveFor(framebuffer)` and closed lingering render passes of other framebuffers via `RequestOutsideRenderPassOperationContext()` before deferring the clear (previously `!scheduler.IsRenderPassActive()` rejected deferred clears on every `A → Clear(B)` transition).
- **Live Retroid Pocket Duo Verification (Skyrim Whiterun Gildergreen Plaza, `Turnip-Duo-v7.58-auto`, `present_fps_cap=0`, `frame_gen=OFF`, `exp_prime_core_isolation=ON`, `ADPF OFF`, `CPU7 1766 MHz`)**:
  - **LRZ (`TU_DEBUG=perf`)**:
    - `draw 0 CmdClearAttachments`: **`8,281 → 0` (100% eliminated)**.
    - Remaining mid-pass `CmdClearAttachments` (`draw 1..3`): **`~2/frame`** (`draw 1: 3,420`, `draw 2: 29`, `draw 3: 646` over ~45s; total LRZ-kill rate `~730/s → ~91/s`, `-87%`).
    - Confirmed LRZ stays active through subsequent draws (`draw 11..193`).
  - **Clean Wi-Fi ADB FPS (no `TU_DEBUG`, empty `debug.mesa.*`)**:
    - Post-load warmup (`33.43s`, `1,486f`): `44.41 fps` (`43.71 → 45.42 fps` rising trend); settled steady-state (`15.76s`, `720f`): **`45.62 fps`** (late 5s **`45.93~46.18 fps`**, `p2p mean 21.92 ms`, `p50 16.73 ms`, `p90 33.47 ms`, `>=50ms: 0`), matching `7c83d09` baseline (`46.09 fps`, `p2p 21.70 ms`) with zero visual glitches on shadows/water/stencil and `0` crashes/`VK_ERROR`. (Note: KGSL `gpubusy`/`gpu_busy_percentage` stayed static/0% in non-root ADB shell.)
- **Decision / Next**:
  - Hold `turnip-duo` R0009 CI build (remaining mid-pass clears are only ~2/frame and `-auto` chooses GMEM/SYSMEM at `tu_cmd_render()` end-of-pass).
  - Next target: **Target B (UBWC / render-pass / cross-title analysis)**.

## Previous Verified Changes (`7c83d09`, 2027-01-01)
- **Upstream Eden Nightly Selective Backports (2 items, non-C++20-module safe)**:
  - `79edc3e` (`src/video_core/buffer_cache/word_manager.h`): `cpu_uploads_clean` (`+16` lines, orthogonal to Duo `200b510`).
  - `db66789` (`src/video_core/engines/sw_blitter/converter.cpp`, `src/tests/video_core/sw_blitter.cpp`, `src/tests/CMakeLists.txt`): CPU 2D software blitter converter fix + unit test (kept `#include "common/container/unordered_map.h"` instead of C++20 `import common.container;`).
- **Live Retroid Pocket Duo Verification (Skyrim Whiterun Gildergreen Plaza, `Turnip-Duo-v7.58-auto`, `gpu_fence_behavior=0 (Immediate)`, `present_fps_cap=0`, `frame_gen=OFF`, `exp_prime_core_isolation=ON`)**:
  - **2-item final (`7c83d09`)**: **`46.09 fps`** (`p2p 21.70 ms`, `1,513f / 32.83s`), `CPU7 1766 MHz`, `CPUCore_0 → 7` / rest `3-6`, `ADPF disabled`, `0` crashes / `0` `VK_ERROR` / `0` flicker.
- **Excluded Upstream Candidates (no separate branch kept per single-branch `main` policy)**:
  - `8aeb5cd` (`src/video_core/query_cache/query_cache.h`: preserve occlusion query publication order) and `79edc3e` `keep_dirty` 4-spot set (`buffer_cache_base.h`: `PendingDownload{copies, valid}` replacing `async_downloads`; `buffer_cache.h`: `ClearDownload`, `CommitAsyncFlushesHigh` `batch.valid.Add`, `PopAsyncBuffers` `keep_dirty` without `LazyRelease`):
    - **Exclusion reason**: On the exact same Skyrim save under identical test conditions, regressed FPS by **`-1.23 fps (-2.7%)`** (`46.09 → 44.86 fps`, `p2p 21.70 → 22.29 ms`). Hashes and 4-spot notes are retained here for future reference if another title requires them.
  - C++20 named module conversion commits (`bdfc5a1`, `5ef642f`, `6c5e4e1`) and `79edc3e` large-SSBO / staging / MultiDrawIndirectCount changes remain held.
- **Measurement Guardrails**:
  - Compare A/B strictly under the **same connection mode** (e.g., offline vs offline, or Wi-Fi ADB vs Wi-Fi ADB; use `<device ip>` in docs instead of actual device/network IPs).
  - For power and NVOL comparisons, measure **unplugged discharging with zero ADB connection and zero periodic polling**.

## Previous Verified Changes (`daef9ed`, 2026-12-31)
- **Prime Core Isolation without ADPF (`exp_prime_core_isolation`, default ON)** (`thread.h/cpp`, `adpf.h/cpp`, `cpu_manager.cpp`, `workers.cpp`, `native.cpp`, `EmulationActivity.kt`):
  - General fallback when the allowed cpuset has 0 efficiency cores, `>= 5` cores, and a single strictly faster prime core (RP Duo `top-app` `3-7`): pins `CPUCore_0` to prime (`cpu7`), pins all other emulation/worker/background threads (`CPUCore_1..3`, `GPU`, `VulkanWorker`, `HostTiming`, `VkPipeline*`, `ImageTranscode`, `MotionSensor`) to non-prime (`cpu3-6`), and disables ADPF via lock-free `std::atomic<bool> g_disabled` (`ReportFrameInterval`/`SetTargetWorkDuration`/`AddCurrentThread` return immediately with zero lock/Binder IPC; `g_has_active_session` skips `dlopen`/`getManager` unless an active session exists).
  - Zero behavior change on devices with efficiency cores (`state.separated == true`) or when the per-game/global setting is OFF (`Common::ReconfigureThreadPlacement()` runs after `ApplySettings()` on launch).
  - Startup log bug fixed: `Common::FlushThreadStartupLogs()` replays topology & ADPF lines after `Log::Initialize()`.
- **Forensic Audit Fixes**:
  - `physical_core.{h,cpp}`: `m_waiting` guarded by `m_guard` to skip redundant `notify_one()` when `Idle()` is not parked (WFE spin untouched).
  - `vk_scheduler.cpp`: lazy `worker_waiting` check strictly under `queue_mutex` in both pushed and forced-empty dispatch paths.
  - `thread_worker.h`: `waiters` counter strictly under `queue_mutex` to skip redundant `wait_condition.notify_all()` when nobody waits (shutdown `notify_all` untouched).
  - `native.cpp`: color console log backend disabled (`SetColorConsoleBackendEnabled(false)`).
  - `frame_gen.cpp` / `vk_rasterizer.cpp`: `fg_depth_dump_now` 30-frame `stat()` gated behind one-shot `fg_depth_dump_arm`.
  - `EmulationFragment.kt`: removed SoC overlay 1000ms timer loop (static 1-shot build + `onResume()` refresh); Perf overlay caches `ActivityManager`/`BatteryManager`/`IntentFilter`, shares single `ACTION_BATTERY_CHANGED` sticky intent, reads 1 line of `/proc/self/statm`, and skips redundant `setBackgroundResource()`.
- **Present FPS Cap UI (`present_fps_cap`, default `0` = Unlimited)** (`settings.h`, `renderer_vulkan.cpp`, `IntSetting.kt`, `SettingsItem.kt`, `RecommendedSettings.kt`, `duo_arrays.xml`, `strings.xml`):
  - Replaced boolean `limit_present_30fps` with `SwitchableSetting<s32> present_fps_cap` choices: `Unlimited (0) / 30 FPS (30) / 40 FPS (40)` (default `0`, per-game, runtime modifiable, skipped when `frame_gen` is ON).
- **Live Retroid Pocket Duo Verification (Skyrim, Unplugged Battery Discharging, 60Hz, `Turnip-Duo-v7.58-auto`, `gpubusy ~8.1%`)**:
  - Stock (`3-7`, ADPF ON): `43.74 fps` (`p2p 22.87ms`, `CPUCore_0/GPU NVOL 157.9/202.0/s`, `4.599 W`).
  - **Prime Isolation (`CPUCore_0→7`, rest `3-6`, ADPF OFF)**: **`45.93 fps` (`+2.19 fps / +5.0%`)**, `p2p 21.77ms`, `50ms: 0`, `CPU7 1766 MHz 100%`, `CPUCore_0/GPU NVOL 78.7/85.4/s (-50~58%)`, `4.881 W`.
  - With `present_fps_cap = 30`: `30.46 fps`, **`3.960 W` (`-0.92 W / -19%`)**, `CPU 57.6°C`; with `40`: `41.02 fps`, `4.665 W`.
  - Final APK smoke check verified: `CPUCore_0 -> 7`, `CPUCore_1..3 / GPU / VulkanWorker / HostTiming / MotionSensor / VkPipelineSeria -> 3-6`, `ADPF disabled while prime core isolation is active`, `prime isolation enabled`.

## Previous Changes (2026-12-30)
- **Bundled Turnip `v7.58` (normal + `-auto`, default `-auto`)**:
  - Repacked `d7f4dc3` APK with `assets/gpu_drivers/Turnip-Duo-v7.58.zip`, `Turnip-Duo-v7.58-auto.zip`, and `default.txt` (`Turnip-Duo-v7.58-auto.zip`), dropping older `v7.52`/`v5.1`/`faux123` zips (APK `35.0 → 28.1 MB`).
  - Verified on RP Duo: `BundledGpuDrivers` auto-installed both zips into `files/gpu_drivers/` and auto-selected `Turnip-Duo-v7.58-auto.zip` in `config/config.ini`.
- **Shader / Pipeline Cache Audit (`src/video_core/renderer_vulkan/vk_pipeline_cache.cpp`)**:
  - Verified Eden uses strictly 2 fixed-name files per title (`cache/shader/<title_id>/vulkan.bin` + `vulkan_pipelines.bin`) and overwrites `vulkan_pipelines.bin` on driver changes — zero stale per-driver cache accumulation (all 8 games total `170 MB`).
  - Cleaned `79 MB` of old debug depth dumps (`files/lossless/fg_depth_dump/`).

## Verified Engine Changes (`d7f4dc3339`, 2026-12-26)
- **Skip FG depth-buffer snapshot when `frame_gen` is OFF** (`vk_rasterizer.cpp`, `renderer_vulkan.cpp`):
  - Previously, if `files/fg_depth_on` existed on device, `RasterizerVulkan::Clear()` broke the render pass, ran 2 pipeline barriers, and executed a full `D24_UNORM_S8_UINT` `vkCmdCopyImage` (`5.76 MB/frame`) on every Skyrim frame even when `Settings::values.frame_gen` was OFF.
  - Gated both the `fg_depth_dump_now` `stat()` poll and the depth snapshot copy + `GetFgDepthSnapshot()` behind `Settings::values.frame_gen.GetValue()`. (Behavior when `frame_gen=ON` is 100% unchanged.)
- **Move Android motion sensors off UI main thread & respect `motion_enabled`** (`EmulationActivity.kt`):
  - Skips registering accelerometer/gyroscope listeners when `NativeConfig.getBoolean("motion_enabled", false)` is false.
  - When enabled, runs sensor callbacks on a dedicated background `HandlerThread("MotionSensor", THREAD_PRIORITY_BACKGROUND)` and caches `flipMotionOrientation` in `onResume` / `onConfigurationChanged` instead of querying `display?.rotation` 100–200×/s inside `onSensorChanged`.
- **Optimize `TextureCache::FeedbackLoopAspects()`** (`texture_cache.h`):
  - Uses `std::countr_zero` bit-scan over active color render targets + early-out when target aspects are saturated (100% exact, avoids scanning all 8 RT slots on every draw).
- **Remove retired `skyrim_cb3_fix_on` dead code** (`vk_graphics_pipeline.cpp`, `buffer_cache_base.h`, `buffer_cache.h`):
  - Skyrim indoor/cave flash & darkening is handled cleanly in `RasterizerVulkan::Clear()` (`skyrim_shadow_mask_fix`, `1278908`).

## Live Retroid Pocket Duo Verification (Skyrim, Normal Power Mode, `Turnip-Duo-v7.54-auto`, `frame_gen=OFF`)
- **Before (`b7d9b99`, 71.3s)**: `40.80 fps` avg (`median 40.34`, `min 36.8`), UI main thread `7.0%` (`1.72 ms/f`), `5.76 MB/frame` D24S8 depth copy active while `frame_gen=OFF`.
- **After (`d7f4dc3`, 72.4s)**: **`41.81 fps` avg** (`median 41.85`, `min 37.7`), UI main thread **`5.5%`** (`1.32 ms/f`, **`-23%`**), `MotionSensor` on background thread (`0.8%`), `0` runtime errors/crashes, `0` depth copies while `frame_gen=OFF`.

## Inherited Verified Baseline (`b7d9b99`)
- Always-1:1 variable FG pacing + display-thread wait (`b7d9b99`), `LSK1 0x3f` pass skipping (`7447bc8`), single internal `Lossless.dll` copy + filename display (`9415b44`), display timing default OFF (`6ae63fe`), Skyrim GPU-stream stencil clear fix (`1278908`), PR `#62` Group A+B (`c412e3b550`), low-latency `limit_present_30fps` (`c5fa5bd`), LSFG Stable v3 (`93403c6`), Gboard fix.

## Device State
- **Retroid Pocket Duo**: Installed & archived as sole Eden Duo APK in `/storage/348D-C4D3/APKs/EdenDuo-v1.4.1-duo-afdbbdf-v758.apk` (`SHA-256 f82f80e53bb1e793b45220f9077bef543707466fd57387daac9af44477f58ad7`; `<USB>\APKs\` sync pending next `MOVESPEED` USB connection).
