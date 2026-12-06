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
- **DXVK (`dxbc` / `spirv` shader compiler subset in `repacker/vendor/dxbc/`)** — zlib License
  (https://github.com/doitsujin/dxvk)
- **SMOL-V (`repacker/vendor/smolv/`)** — MIT / Public Domain (Aras Pranckevičius, https://github.com/aras-p/smol-v)
- **LZ4 (`repacker/vendor/lz4/`)** — BSD-2-Clause License (Yann Collet, https://github.com/lz4/lz4)
- **Khronos Vulkan / SPIR-V Headers** — Apache-2.0 License
- **Android NDK / SDK** — Apache-2.0 License

## External Proprietary Components (User-Supplied Only)

- **Schedule I** (TVGS) — Must be legally owned by the user; imported on-device via OBB or PC game folder.
- **Unity 2022.3.62f2 Android IL2CPP Runtime** (`libunity.so`, `libmain.so`, `classes.jar`,
  `UnityPlayerActivity.java`) — Installed separately via Unity Hub and pointed to via
  `UNITY_ANDROID_DIR` / `tools/fetch_unity_android.sh`. Not distributed in Git.
