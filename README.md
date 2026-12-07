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

## Quick Start (End User — Zero PC Tools Required!)

1. **Download & install** `Schedule1-Android-Lazy-0.4.0.apk` from [Releases](https://github.com/zwaetschge/schedule-1-android/releases) on an `arm64-v8a` Android 10+ (API 29+) device with Vulkan support.
2. **Copy your own legally owned Steam `Schedule I` folder** (or a `.zip` of it) onto your phone.
3. **Open the Schedule I Launcher**:
   - Tap **Import Steam Game Folder ("Schedule I")** and select your copied Steam folder, **OR**
   - Tap **Import Steam ZIP or OBB (.zip / .obb)** and select your `.zip` archive (or a pre-built `main.1.com.schedule1.recomp.obb`).
   - The built-in native ARM64 converter (`libs1repack.so`) automatically compiles all 26,989 DXBC shaders to Vulkan SPIR-V/SMOL-V, applies Android Vulkan/URP patches, and builds `main.1.com.schedule1.recomp.obb` directly on your device!
4. *(Optional)* Tap **Run ARM64 Lazy JIT Self-Test** to verify `DllMain` + `il2cpp_init` and warm the JIT cache.
5. Tap **Play Schedule I (Vulkan)**.

## Multiplayer (LAN & Custom Relay Server)

- **Same Wi-Fi / LAN (Zero-Config):**
  1. Leave **Connection mode** on **LAN (Same Wi-Fi)** and pick a player name on each device.
  2. **Host:** Launch the game and create/load a multiplayer lobby as usual — your device automatically starts a local hub (`:27060`) and broadcasts a LAN beacon (`:27061`).
  3. **Friends:** Tap **Scan LAN / Server Lobbies** in the launcher and tap the discovered lobby (or type the host's LAN IP shown in the launcher and tap **Direct Join IP:Port & Play**).
- **Internet / Cross-Network (Own Relay Server):**
  1. Run the zero-dependency relay server on any Linux host/VPS/NAS (see [server/README.md](server/README.md)):
     ```bash
     python3 server/s1_relay_server.py --host 0.0.0.0 --port 27060
     ```
  2. Select **Custom Relay Server** in the launcher, enter `your-server:27060`, host as usual, and friends join via **Scan LAN / Server Lobbies**.

---

## Building From Source

### 1. Provide Unity `2022.3.62f2` Android IL2CPP Runtime
Install Unity `2022.3.62f2` with **Android Build Support** in Unity Hub, then stage its runtime files (gitignored under `third_party/`):

```bash
UNITY_ANDROID_DIR="/path/to/Unity/Hub/Editor/2022.3.62f2/Editor/Data" \
  ./tools/fetch_unity_android.sh
```

### 2. Build the Clean-Room ARM64 Lazy JIT APK (No PC Game Files Needed)

```bash
# Directly on a host with Rust (aarch64-linux-android), Android NDK r27+, SDK 35, JDK 17:
./build.sh --lazy

# Or reproducibly inside Docker (Linux / Windows WSL2):
docker build -t schedule1-build -f docker/Dockerfile .
docker run --rm -v "$PWD:/w" -w /w schedule1-build bash /w/build.sh --lazy
```

Output: `out/Schedule1-Android-Lazy-<version>.apk` (100% clean-room, signed & 16-KB page aligned).

### 3. Self-Build ARM64 AOT APK (With Automatic Lazy-JIT Fallback)

For zero first-launch JIT compilation warmup and maximum sustained CPU performance on mid-range SoCs, precompile your own PC copy's `GameAssembly.dll` into optimized `aarch64-linux-android` code bundled inside a local AOT APK (any unharvested dynamic target falls back seamlessly to the embedded Cranelift Lazy JIT):

```bash
# Directly on host:
./build.sh --aot "/path/to/Schedule I"

# Or reproducibly inside Docker (Linux / Windows WSL2):
docker build -t schedule1-build -f docker/Dockerfile .
docker run --rm -v "$PWD:/w" -v "/path/to/Schedule I:/game:ro" -w /w \
  schedule1-build bash /w/build.sh --aot /game
```

Output: `out/Schedule1-Android-AOT-<version>.apk` (signed & 16-KB page aligned; never redistribute AOT APKs containing code compiled from your personal game copy).

### 4. Build & Run the Linux x86-64 Lazy JIT Verification Host

```bash
./build.sh --host
./build/host-lazy/s1-host-lazy "/path/to/Schedule I/GameAssembly.dll" "/path/to/Schedule I/Schedule I_Data"
```

### 5. Clean-Tree IP & Localization Audit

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
