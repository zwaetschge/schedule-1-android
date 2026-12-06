# Changelog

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
