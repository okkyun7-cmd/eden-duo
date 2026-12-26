# Eden Duo Fork — Status

- **Updated**: 2026-12-26 21:27
- **Active Branch**: `main`
- **Verified APK**: Local incremental release build (`35.0 MB`, SHA-256 `0c4cf1f9eff64b86d256313b8ef55a7a6624bb80545a4d1cbed808b1e3eb54b0`, signed with `debug.keystore` matching CI)

## Latest Verified Changes (2026-12-26)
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
- **After (72.4s)**: **`41.81 fps` avg** (`median 41.85`, `min 37.7`), UI main thread **`5.5%`** (`1.32 ms/f`, **`-23%`**), `MotionSensor` on background thread (`0.8%`), `0` runtime errors/crashes, `0` depth copies while `frame_gen=OFF`.

## Inherited Verified Baseline (`b7d9b99`)
- Always-1:1 variable FG pacing + display-thread wait (`b7d9b99`), `LSK1 0x3f` pass skipping (`7447bc8`), single internal `Lossless.dll` copy + filename display (`9415b44`), display timing default OFF (`6ae63fe`), Skyrim GPU-stream stencil clear fix (`1278908`), PR `#62` Group A+B (`c412e3b550`), low-latency `limit_present_30fps` (`c5fa5bd`), LSFG Stable v3 (`93403c6`), Gboard fix.

## Device State
- **Retroid Pocket Duo (`eaaf5d76`)**: Installed & archived as sole Eden Duo APK in `/storage/348D-C4D3/APKs/`.
