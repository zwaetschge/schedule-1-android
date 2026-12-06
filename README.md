# Schedule I — Android Port (`arm64-v8a`)

**[Deutsch (README.de.md)](README.de.md)**

A **Bring Your Own Game (BYOG)** clean-room Android (`arm64-v8a`) compatibility port for **Schedule I** (Unity `2022.3.62f2` IL2CPP, TVGS), running natively on Android Vulkan with an on-device **Cranelift ARM64 Lazy JIT** and persistent disk cache.

> **Legal / Clean-Room Notice:** This repository contains **zero** copyrighted Schedule I game assets, binaries, lifted game code, or proprietary Unity Editor runtime binaries. You must supply your own legally owned PC copy of Schedule I (and Unity `2022.3.62f2` Android runtime when building from source).

---

## Verified On-Device Screenshots (AYN Odin 3 · Vulkan)

| Main Menu | Hyland Point | Dealership |
| :---: | :---: | :---: |
| ![Main Menu](docs/shot_odin3_menu.jpg) | ![Hyland Point](docs/shot_odin3_hyland.jpg) | ![Dealership](docs/shot_odin3_dealership.jpg) |

---

## Key Features

- **Clean-Room On-Device Cranelift ARM64 Lazy JIT (`jit/` -> `libs1jit.a`)**:
  - Translates Win64 x86-64 `GameAssembly.dll` functions on demand into native ARM64 machine code using `iced-x86` + `cranelift-codegen` with W^X executable slabs.
  - **Zero hardcoded game RVAs** — dynamically binds all PE IAT imports (including `WS2_32.dll` ordinals), dynamically resolves all 241 Unity 2022.3 `il2cpp_*` PE exports, and structurally auto-detects MSVC `.pdata` C++ FH4 / FH3 / SEH / GS exception handlers.
  - **ASLR-Safe Persistent Disk Cache** (`jit_cache/s1jit-v1-<arch>-<sha16>.bin`) with bulk slab loading so repeat launches boot cleanly with zero recompilation.
  - **One Compact Clean-Room APK** instead of ~1.2 GB split static-AOT APKs.
- **Native Unity 2022.3.62f2 Vulkan Rendering (`-force-vulkan`)**:
  - Runs the real Android `libunity.so` Vulkan renderer paired with our custom `libil2cpp.so` compatibility bridge.
  - Offline PC-side single-OBB & DXBC-to-SPIR-V shader repacker (`tools/build_android_obb.py`, `tools/s1_repack_vulkan_assets.py`).
- **Bilingual Android Launcher (English & German)**:
  - Automatically follows Android system language (`android/res/values/strings.xml` + `android/res/values-de/strings.xml`).
  - Built-in SAF importer for `main.1.com.schedule1.recomp.obb` (progress bar + MB/s) and PC game folder fallback (`GameAssembly.dll` + `global-metadata.dat`).
  - Live JIT cache monitor, **Clear JIT Cache**, **Run ARM64 Lazy JIT Self-Test**, and full Android gamepad-to-XInput bridging.
- **16-KB Page Aligned**: ELF `PT_LOAD` (`0x4000`) and APK aligned for Android 15+ devices.

---

## Quick Start (End User)

1. **Install the Clean-Room Lazy JIT APK** (`Schedule1-Android-Lazy-0.2.0.apk`) on an `arm64-v8a` Android 10+ (API 29+) device with Vulkan support.
2. **Prepare your own PC game data OBB** from your legally owned Steam copy of Schedule I using `tools/build_android_obb.py` (produces a single unified `main.1.com.schedule1.recomp.obb`).
3. **Open the Schedule I Launcher**:
   - Tap **Import Game Data Pack (.obb / .zip)** and select your `main.1.com.schedule1.recomp.obb`.
   - *(Optional)* If your OBB does not embed `GameAssembly.dll`, tap **Import PC Game Folder** and select your Schedule I installation folder.
4. *(Optional)* Tap **Run ARM64 Lazy JIT Self-Test** to verify `DllMain` + `il2cpp_init` and warm the JIT cache.
5. Tap **Play Schedule I (Vulkan)**.

---

## Building From Source

### 1. Provide Unity `2022.3.62f2` Android IL2CPP Runtime
Install Unity `2022.3.62f2` with **Android Build Support** in Unity Hub, then stage its runtime files (gitignored under `third_party/`):

```bash
UNITY_ANDROID_DIR="/path/to/Unity/Hub/Editor/2022.3.62f2/Editor/Data" \
  ./tools/fetch_unity_android.sh
```

### 2. Build the Clean-Room ARM64 Lazy JIT APK

```bash
# Directly on a host with Rust (aarch64-linux-android), Android NDK r27+, SDK 35, JDK 17:
./build.sh --lazy

# Or reproducibly inside Docker:
docker build -t schedule1-build -f docker/Dockerfile .
docker run --rm -v "$PWD:/w" -w /w schedule1-build bash /w/build.sh --lazy
```

Output: `out/Schedule1-Android-Lazy-0.2.0.apk` (signed & 16-KB page aligned).

### 3. Build & Run the Linux x86-64 Lazy JIT Verification Host

```bash
./build.sh --host
./build/host-lazy/s1-host-lazy "/path/to/Schedule I/GameAssembly.dll" "/path/to/Schedule I/Schedule I_Data"
```

### 4. Clean-Tree IP & Localization Audit

```bash
./build.sh --audit
```

---

## Architecture Overview

| Directory | Purpose |
| --- | --- |
| `jit/` | Clean-room Rust Cranelift ARM64/x86-64 JIT (`iced-x86` + `cranelift-codegen`), W^X arena, ASLR-safe disk cache |
| `runtime/` | Win64-to-POSIX shim, dynamic PE loader/IAT binder, MSVC x64 FH3/FH4/SEH unwinder (`runtime/se64/`), 241 dynamic `il2cpp_*` exports, Unity 2022.3/Mono iCall signatures, JNI bridge, offline SteamAPI stub |
| `android/` | Bilingual (EN/DE) Android launcher, SAF OBB/folder importer, JIT cache controls, `Schedule1UnityActivity` gamepad bridge |
| `tools/` | Lazy JIT host/Android build scripts, Unity runtime staging helper, single-OBB & DXBC->SPIR-V repacker, optional static AOT lifter |
| `scripts/` | Pre-release clean-tree IP, binary, privacy & EN/DE string parity audit (`audit-clean-tree.py`) |
| `port/` | Verification log and technical status (`RECOMP_STATUS.md`) |

---

## License

MIT License — see [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Schedule I is a trademark of TVGS; this project is an unofficial independent compatibility tool.
