# Third-Party Notices

This repository contains clean-room compatibility runtime, Cranelift JIT, Android launcher,
and build/asset-repacking tooling for running a user's legitimately owned PC copy of
**Schedule I** (TVGS) on Android (`arm64-v8a`).

**No copyrighted game assets, binaries, or proprietary Unity Editor runtime files are
included in this repository.**

## Open-Source Dependencies

- **Cranelift (`cranelift-codegen`, `cranelift-frontend`)** — Apache-2.0 with LLVM-exception
  (https://github.com/bytecodealliance/wasmtime)
- **iced-x86** — MIT License (https://github.com/icedland/iced)
- **Android NDK / SDK** — Apache-2.0 License
- **DXVK / SPIRV-Tools (optional for PC-side shader repacking via `tools/s1_dxbc2spv.cpp`)** — zlib / Apache-2.0

## External Proprietary Components (User-Supplied Only)

- **Schedule I** (TVGS) — Must be legally owned by the user; imported on-device via OBB or PC game folder.
- **Unity 2022.3.62f2 Android IL2CPP Runtime** (`libunity.so`, `libmain.so`, `classes.jar`,
  `UnityPlayerActivity.java`) — Installed separately via Unity Hub and pointed to via
  `UNITY_ANDROID_DIR` / `tools/fetch_unity_android.sh`. Not distributed in Git.
