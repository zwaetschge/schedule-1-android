# Changelog

## 0.4.7 — Native Crash Backtrace & Android 11–16 Exit Diagnostics + Mali/Non-Adreno GPU Detection (2026-12-10)
- **Native Crash Backtrace Capture (`crash.log`) for Silent `:game` Exits (#2, #4)**:
  - Installed an async-signal-safe `SA_SIGINFO | SA_ONSTACK` signal handler (`SIGSEGV`/`SIGABRT`/`SIGBUS`/`SIGILL`/`SIGFPE`/`SIGTRAP`) in `runtime/s1_il2cpp_so.c` that writes exact signal, fault address, ARM64 registers (`PC`/`LR`/`SP`/`FP`/`X0-X3`), `dladdr()` library+symbol offsets, `_Unwind_Backtrace` stack frames, and last thread `il2cpp_*` / iCall breadcrumbs to `crash.log` (while chaining cleanly to `libsigchain`/Unity/Android tombstoned).
- **Android 11–16 `ApplicationExitInfo` + `-b crash` Log Capture in `Export Log (GitHub)`**:
  - `LauncherActivity.java` now includes `ActivityManager.getHistoricalProcessExitReasons` (with human-readable exit reasons, PSS/RSS memory, and plain-text / binary Tombstone protobuf backtrace extraction), prepends `crash.log`, and queries `logcat -b main -b crash` (`tombstoned`, `Vulkan`, `mali`, `AdrenoVK`).
- **Accurate Non-Adreno / Mali GPU Detection**:
  - `s1_vk_gpu_summary()` (`runtime/s1_vk_driver.cpp`) now lazily probes `libvulkan.so` (`VkPhysicalDeviceProperties.deviceName`) even in the launcher process so Mali/Immortalis/Xclipse GPUs show their real GPU model instead of `GPU: unknown`.
- **Version Bump**: `versionCode=8`, `versionName=0.4.7-lazy`.

## 0.4.6 — Version-Independent URP Forward Lighting Fix & Controller R2 Trigger Fix (2026-12-10)
- **Fixed Severe Red/Black Lighting Glitches on Newer Steam Builds (#6)**:
  - Replaced hardcoded `m_PathID` checks in `repacker/src/s1_obb_builder.cpp` (`globalgamemanagers.assets`) with version-independent `MonoBehaviour` `m_Name` matching (`Deferred Renderer` → Forward `0` + clear `PostProcessData`, `URP_0Low/1Med/2High/3Ultra`, and `ScriptableRendererFeature` toggles: `ScreenSpaceAmbientOcclusion`, `Beautify`, `GodRaysRenderFeature`, `VFXRainFeature`, `DecalRendererFeature`, `GrabScreenFeature`, `Liquid Volume Depth PrePass`).
  - Fixes newer Steam updates (e.g. `63.7 MB` `GameAssembly.dll` / `2752.5 MB` OBB) where shifted `m_PathID`s left URP in Deferred Rendering + SSAO/PostProcess (causing red/black lighting artifacts and heavy GPU load/heat on both Turnip and System Vulkan). *(Users who hit red/black lighting on newer Steam builds should re-import their Steam folder once in `v0.4.6-lazy` to regenerate the OBB with Forward URP enabled.)*
- **Fixed Controller R2/L2 Trigger Sticking & Mid-Drag Release (#7)**:
  - Separated digital `KEYCODE_BUTTON_R2`/`L2` key state from analog `AXIS_RTRIGGER`/`AXIS_GAS` axis state in `Schedule1UnityActivity.java`, added an `8%` analog trigger deadzone, ignored duplicate digital `R2`/`L2` events on controllers with analog trigger axes, and reset gamepad state on `onPause()`.
- **Runtime Polish**: Added `KERNEL32.dll!SetThreadDescription` stub (`S_OK`) in `runtime/s1_win64_shim.c` to eliminate worker-thread log spam.
- **Version Bump**: `versionCode=7`, `versionName=0.4.6-lazy`.

## 0.4.5 — Hotfix: Dynamic OBB VersionCode Migration & Android 15 OBB Mount Fix (2026-12-09)
- **Fixed Android 15 OBB Mount / `User denied external storage read permission` / `"Not enough storage space"` (#6)**:
  - Unity 2022.3.62f2 mounts `main.<versionCode>.com.schedule1.recomp.obb`; bumping `versionCode` in `v0.4.4` left existing `main.1.com.schedule1.recomp.obb` files unmounted, causing Unity to fall back to deprecated `READ_EXTERNAL_STORAGE` (auto-denied on Android 13–16) and report `"Not enough storage space to install required resources"`.
  - Added `Schedule1UnityActivity.resolveMainObbFile()` to dynamically match `PackageInfo.getLongVersionCode()` (`main.6.com.schedule1.recomp.obb`) and **atomically rename** any existing `main.<old>.com.schedule1.recomp.obb` in `< 1 ms` with zero re-import or extra disk space across all future updates.
  - Added `unityplayer.SkipPermissionsDialog=true` metadata to prevent Unity from requesting deprecated external-storage permissions on Android 13–16.
  - Diagnostic log header now includes the active OBB filename alongside its size.
- **Version Bump**: `versionCode=6`, `versionName=0.4.5-lazy`.

## 0.4.4 — Hotfix: CriticalSection Imports, Jump-Table JIT Fix & Export Log (2026-12-09)
- **Fixed Missing Win64 Imports on Newer Steam Builds (Issue #6)**: Implemented `KERNEL32.dll!InitializeCriticalSectionAndSpinCount`, `TryEnterCriticalSection`, `SetCriticalSectionSpinCount`, `TryAcquireSRWLockExclusive`, `TryAcquireSRWLockShared`, `WakeConditionVariable`, and missing console/module/I/O stubs (`WriteConsoleW`, `ReadConsoleW`, `GetExitCodeProcess`, `OpenFileMappingW`, `GetOverlappedResult`, `CancelIoEx`, `K32GetModuleBaseNameW`) in `runtime/s1_win64_shim.c`.
- **Fixed World-Loading JIT Panic (`0x181da14d5`, Issue #3)**: Always terminate basic blocks at `int3` (`0xCC`) so MSVC inline 32-bit switch jump tables are never decoded as instructions, guard legacy MMX/AVX register operands cleanly instead of panicking in `xmm_index().unwrap()`, and wrap JIT lowering in `catch_unwind`.
- **Export Log (GitHub) & Spam Deduplication (Issues #1/#2/#4)**: Added SAF **Export Log (GitHub)** (`ACTION_CREATE_DOCUMENT`, EN/DE) with full diagnostic header and deduplication of repeated `async texture load` spam so crash/OOM lines are preserved.
- **Version Bump**: `versionCode=5`, `versionName=0.4.4-lazy`.

## 0.4.0 — LAN & Custom Relay Server Multiplayer (2026-12-06)
- **Clean-Room LAN & Relay Steamworks Multiplayer (`runtime/s1_steam_shim.c`)**:
  - Full `Steamworks.NET` 20+ Flat C API + `ManualDispatch` + `ISteamMatchmaking` (Lobbies, KV Data, Chat Messages, Members) + `ISteamNetworkingSockets` (`FishySteamworks` P2P virtual sockets & poll groups).
  - **LAN Mode (Zero-Config Same Wi-Fi):** Hosting a lobby in-game automatically opens an embedded local TCP hub (`:27060`) + broadcasts UDP discovery beacons (`:27061`). Friends on the same network see the lobby directly in the launcher and join with one tap (or via direct `IP:Port`).
  - **Custom Relay Server Mode (`server/s1_relay_server.py` + `server/Dockerfile`):** Zero-dependency Python 3 `asyncio` lobby & P2P relay server — works across the Internet, mobile networks, and NAT/CGNAT with a single outbound TCP connection per player.
  - Verified end-to-end across two separate OS processes (`tests/test_mp_e2e.c`) for BOTH LAN Direct and Dedicated Relay Server modes (Lobby creation/join, KV data sync, lobby chat, bidirectional FishySteamworks P2P packets).
- **Bilingual Multiplayer Launcher UI (EN/DE)**:
  - Player name, connection mode (`LAN` / `Custom Relay Server` / `Offline`), device LAN IP display, live **Scan LAN / Server Lobbies** browser, and one-tap **Direct Join IP:Port & Play**.

## 0.3.0 — Direct On-Device Steam Folder & ZIP Importer (2026-12-06)
- **Zero-PC-Setup On-Device Converter (`repacker/` → `libs1repack.so`, ARM64 16-KB aligned)**:
  - Open your raw Steam `"Schedule I"` game folder **or** a `.zip` of it directly in the Android Lazy Launcher — no Python or PC repacking script needed!
  - Multi-threaded native ARM64 DXBC → Vulkan SPIR-V → SMOL-V shader compiler (DXVK `dxbc_compiler` + Aras SMOL-V), Unity 2022.3.62f2 `SerializedShader` Vulkan repacker, Android/URP/scene asset patcher, parallel `UnityFS v6` LZ4HC `data.unity3d` builder, and strict ZIP32 `main.1.com.schedule1.recomp.obb` writer.
  - Verified end-to-end against a full 6.3 GiB Steam copy of Schedule I: all **26,989 / 26,989** unique DXBC shaders compiled and repacked into a valid 2.74 GiB ZIP32 OBB in **50.5 seconds**.
- **Unity OBB Mount Assets Fixed**:
  - Bundled `assets/unity_obb_guid`, `assets/bin/Data/unity_app_guid`, and `assets/bin/Data/boot.config` inside the APK so `libunity.so` mounts `main.1.com.schedule1.recomp.obb` seamlessly.
- **Upgraded Bilingual Launcher (EN/DE)**:
  - Two one-tap import options: **Import Steam Game Folder ("Schedule I")** and **Import Steam ZIP or OBB (.zip / .obb)** with automatic OBB vs Steam-ZIP detection, screen keep-awake during conversion, and 5-step localized progress reporting.

## 0.2.0 — Clean-Room ARM64 Lazy JIT & Bilingual Launcher (2026-12-06)
- **Clean-Room Cranelift ARM64/x86-64 Lazy JIT (`jit/` -> `libs1jit.a`)**:
  - Compiles Schedule I's `GameAssembly.dll` x86-64 Win64 PE functions on-device into native ARM64 (Android) or x86-64 (Linux host) machine code with W^X arena protection.
  - Persistent ASLR-safe disk cache (`jit_cache/s1jit-v1-<arch>-<sha16>.bin`) with bulk slab loading so subsequent launches load all compiled functions with zero recompilation.
  - Zero lifted game code and zero hardcoded game RVAs: dynamic PE Import Directory binding (including `WS2_32.dll` ordinals), dynamic PE Export Directory resolution for all 241 `il2cpp_*` C API exports, and structural MSVC `.pdata` FH4/FH3/SEH/GS exception handler auto-detection.
- **Single Clean-Room APK (`Schedule1-Android-Lazy-0.2.0.apk`)**:
  - Replaces the old ~1.2 GB 3-split static AOT APKs with a single compact clean-room APK (`libil2cpp.so` + Unity 2022.3.62f2 Vulkan runtime).
  - 16-KB ELF `PT_LOAD` and APK page alignment for Android 15+ compatibility.
- **Bilingual Android Launcher (EN/DE)**:
  - Full English (`res/values/strings.xml`) and German (`res/values-de/strings.xml`) localization following Android system language.
  - Built-in Storage Access Framework (SAF) importer for single unified `.obb`/`.zip` data packs (with progress bar & transfer speed) plus PC game folder fallback importer.
  - Live JIT disk cache inspection, "Clear JIT Cache", "Run ARM64 Lazy JIT Self-Test", and automatic cache flush on pause/destroy.

## 0.1.0 — Initial Static AOT ARM64 Port
- Static x86-64 -> C11 recompilation of `GameAssembly.dll` for `arm64-v8a` paired with native Unity 2022.3.62f2 Vulkan (`-force-vulkan`).
- Offline DXBC -> SPIR-V shader repacking and single unified OBB builder (`tools/build_android_obb.py`).
- Android gamepad-to-XInput bridge verified end-to-end on AYN Odin 3 (Snapdragon 8 Elite, Android 15) across Main Menu, Hyland Point, RV, and Dealership.
