# Eden Duo Fork — Status

- **Updated**: 2026-12-30 13:42
- **Active Branch**: `main`
- **Verified HEAD**: `d7f4dc3339`
- **Verified APK**: `EdenDuo-v1.4.1-duo-d7f4dc3-v758.apk` (`29,499,482 B`, SHA-256 `92bf77b4e7429744f125e8f19afd659e71f4f0fa2575e893b97e86cec210495a`, signed with `debug.keystore` matching CI, archived in `SD\APKs\` & `E:\APKs\`)

## Latest Verified Changes (2026-12-30)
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
- **Retroid Pocket Duo (`eaaf5d76`)**: Installed & archived as sole Eden Duo APK in `/storage/348D-C4D3/APKs/EdenDuo-v1.4.1-duo-d7f4dc3-v758.apk` & `E:\APKs\EdenDuo-v1.4.1-duo-d7f4dc3-v758.apk`.
