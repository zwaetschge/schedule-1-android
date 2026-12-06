# Schedule I — Android Compatibility Port (`arm64-v8a`)

## Architecture
- **Engine**: Unity `2022.3.62f2` (Win64 IL2CPP, TVGS) paired with native Android Unity `libunity.so` + Vulkan renderer (`-force-vulkan`).
- **Two Modes**:
  - **Clean-Room Lazy JIT (`./build.sh --lazy`, default)**: Contains ZERO copyrighted game files, ZERO lifted game code, and ZERO hardcoded game RVAs. Uses a clean-room Rust Cranelift ARM64/x86-64 JIT (`jit/` -> `libs1jit.a`) integrated directly into `libil2cpp.so` (`-DS1_LAZY_JIT=1`) with dynamic PE Export/Import binding, structural MSVC `.pdata` FH3/FH4/SEH exception handler auto-detection, and a persistent ASLR-safe disk cache (`jit_cache/s1jit-v1-<arch>-<sha16>.bin`).
  - **Expert Static AOT (`tools/s1_lift_all.py`)**: Optional local static recompilation of the user's own `GameAssembly.dll` into C11 translation units.
- **Graphics & Assets**: Native Unity 2022.3.62f2 Vulkan backend (`-force-vulkan`) fed by a user-built single unified OBB (`tools/build_android_obb.py` + `tools/s1_repack_vulkan_assets.py` transcoding DXBC -> SPIR-V).
- **Input**: Native Android gamepad events (`KeyEvent` + `MotionEvent`) bridged in `Schedule1UnityActivity.java` -> `Schedule1Bridge.nativeUpdateGamepad` -> Win32 XInput (`runtime/s1_win64_shim.c`).
- **Steam**: Offline-stubbed in `runtime/s1_steam_shim.c`.

## Key Directories
- `jit/` — Clean-room Rust Cranelift ARM64/x86-64 JIT (`iced-x86` + `cranelift-codegen`) with W^X arena + bulk-loading persistent disk cache.
- `runtime/` — Win64-to-POSIX guest runtime, dynamic PE loader/binder, MSVC x64 SEH/C++ FH3/FH4 unwinder (`runtime/se64/`), 241 dynamic `il2cpp_*` exports (`s1_il2cpp_exports_lazy.c`), Unity 2022.3/Mono BCL iCall signatures (`s1_icall_sigs.c`), JNI bridge (`s1_il2cpp_so.c`), offline SteamAPI shim (`s1_steam_shim.c`).
- `android/` — Bilingual (EN/DE) Android launcher (`com.schedule1.recomp`), SAF `.obb`/`.zip` & PC folder importer, JIT cache manager, self-test runner, and `Schedule1UnityActivity` gamepad bridge.
- `tools/` — Host/Android Lazy JIT build scripts (`build_host_lazy.sh`, `build_lazy_apk.sh`, `fetch_unity_android.sh`), single-OBB & DXBC->SPIR-V asset repacker (`build_android_obb.py`, `s1_repack_vulkan_assets.py`, `s1_dxbc2spv.cpp`), and optional static AOT lifter (`s1_lift*.py`).
- `scripts/audit-clean-tree.py` — Pre-release IP, binary, and privacy audit.

## Repository Rules
- **Never commit copyrighted game files, Unity binaries, or build outputs**: `third_party/`, `work/`, `build/`, `out/`, `jit/target/`, `*.apk`, `*.obb`, `*.so`, `*.dll`, `*.keystore`, `*.dat`, `*.assets` are gitignored.
- **Clean-tree audit**: Run `python3 scripts/audit-clean-tree.py` before every release; it must pass with 0 findings.
- **Launcher localization (EN/DE)**: All Android launcher UI texts (including importer progress and error messages) must be localized in English (`android/res/values/strings.xml`, default) and German (`android/res/values-de/strings.xml`) following the Android system language; never hardcode single-language UI strings in Java.
- **OBB compatibility**: Keep `android:versionCode="1"` in `android/AndroidManifest.xml` so Unity `libunity.so` mounts `main.1.com.schedule1.recomp.obb`.
