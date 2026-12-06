# Schedule I — Android Port Status & Verification

## Architecture Summary
- **Target Game**: Schedule I (Unity `2022.3.62f2`, Win64 IL2CPP, TVGS)
- **Android ABI**: `arm64-v8a` (API 29–35, 16-KB ELF & APK page aligned)
- **Graphics**: Native Android Unity `libunity.so` + Vulkan (`-force-vulkan`) with PC-side DXBC -> SPIR-V shader repacking
- **Execution Engine**: Clean-Room Rust Cranelift Lazy JIT (`jit/` -> `libs1jit.a`) compiled directly into `libil2cpp.so` (`-DS1_LAZY_JIT=1`), with optional static AOT tooling retained in `tools/s1_lift*.py`

## Clean-Room Lazy JIT Verification (v0.2.0)

### 1. Dynamic PE Binding & Structural EH Auto-Detection
Verified against a legitimate PC copy of Schedule I (`GameAssembly.dll`, 64 MiB, 211,950 `.pdata` entries, 9,182 EH entries):
- **PE IAT Dynamic Binding**: 234 imports bound dynamically from PE Import Directory (including `WS2_32.dll` ordinal-to-name mapping).
- **PE Export Dynamic Resolution**: 241 standard Unity 2022.3 `il2cpp_*` C API exports resolved dynamically with zero hardcoded RVAs.
- **MSVC x64 EH Handler Auto-Detection**: All 5 statically-linked CRT exception handlers automatically classified from `.pdata` structure (`__CxxFrameHandler4`, `__CxxFrameHandler3`, `__C_specific_handler`, `__GSHandlerCheck_EH`, `__GSHandlerCheck_SEH`).

### 2. Host x86-64 End-to-End Lazy JIT Boot (`s1-host-lazy`)
| Run | Mode | Functions Compiled | Loaded From Disk Cache | Cache Size | Result | Wall Time |
| --- | --- | ---: | ---: | ---: | --- | ---: |
| Run 1 | Cold Lazy JIT | 1,247 | 0 | 2.1 MiB (`2,130,263 B`) | `DllMain rc=0`, `il2cpp_init rc=0`, 111 managed assemblies (`Assembly-CSharp.dll`, `Unity.InputSystem.dll`, `FishNet.Runtime.dll`, ...) | **2.29 s** |
| Run 2 | Warm Cache Reload | **0** | **1,247** | 2.1 MiB | `DllMain rc=0`, `il2cpp_init rc=0`, 111 managed assemblies | **0.95 s** |

### 3. Clean-Room ARM64 Lazy JIT + On-Device Steam Repacker + LAN/Relay Multiplayer APK (`out/Schedule1-Android-Lazy-0.4.0.apk`)
- **Single APK Size**: **~33 MiB** (replaces ~1.2 GB across 3 split static-AOT APKs, zero PC scripts required).
- **Native `libil2cpp.so` (`arm64-v8a`)**: **~6.1 MiB** stripped, **241** dynamic `il2cpp_*` exports + **9** `Schedule1Bridge` JNI exports (incl. LAN & Relay Multiplayer), 16-KB aligned (`0x4000`).
- **Native `libs1repack.so` (`arm64-v8a`)**: **1.8 MiB** stripped, 16-KB aligned (`0x4000`) — converts a raw 6.3 GiB Steam `Schedule I` folder or `.zip` directly on-device (**26,989 / 26,989** DXBC→Vulkan SPIR-V→SMOL-V shaders + Android/URP patches + `UnityFS v6` LZ4HC `data.unity3d` + ZIP32 OBB; verified in **50.48 s** on Linux host).
- **Multiplayer (`runtime/s1_steam_shim.c` + `server/s1_relay_server.py`)**: Two-process E2E verified (`tests/test_mp_e2e.c`) in BOTH **LAN Direct** (embedded host TCP hub `:27060` + UDP beacon `:27061`) and **Dedicated Relay Server** modes (Lobby Create/List/Join, KV Data Sync, Lobby Chat, bidirectional `FishySteamworks` `ISteamNetworkingSockets` P2P messages).
- **Unity Mount Assets**: Bundles `assets/unity_obb_guid`, `assets/bin/Data/unity_app_guid`, and `assets/bin/Data/boot.config`.
- **APK Packaging & Signing**: `zipalign -P 16` (16-KB page aligned), `apksigner verify --verbose` PASS (APK Signature Scheme v3, 1 signer).
- **Launcher Localization**: 100% English (`res/values/strings.xml`) + German (`res/values-de/strings.xml`) parity verified by `scripts/audit-clean-tree.py`.

### 4. Hardware Rendering & Gameplay Baseline (AYN Odin 3 · Snapdragon 8 Elite · Android 15)
- Native Unity 2022.3.62f2 Vulkan pipeline verified across Main Menu, Hyland Point exterior/terrain/trees/shadows, RV interior, and Dealership (`docs/shot_odin3_*.jpg`).
- Single unified OBB (`main.1.com.schedule1.recomp.obb`) auto-extraction of `GameAssembly.dll`, `global-metadata.dat`, and `StreamingAssets/` verified.
- Android gamepad (`KeyEvent` + `MotionEvent`) -> Win32 XInput bridge verified in-game.
