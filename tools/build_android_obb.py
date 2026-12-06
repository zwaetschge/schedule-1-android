#!/usr/bin/env python3
"""Package user-supplied Schedule I_Data (+ Vulkan-repacked .assets overrides) into
Unity 2022.3.62f2's native Android OBB expansion archives:
  - main.1.com.schedule1.recomp.obb  (< 4 GB, strictly ZIP32!)
  - patch.1.com.schedule1.recomp.obb (< 4 GB, strictly ZIP32!)

Unity 2022.3.62f2's `libunity.so` (`MountObbs` -> `VerifyAndMountObb` -> `PreMountValidateObb`):
  1. Reads `assets/unity_obb_guid` from `base.apk`.
  2. Mounts `<obbDir>/main.<ver>.<pkg>.obb` and `<obbDir>/patch.<ver>.<pkg>.obb`.
  3. Validates root entry `unity_obb_guid` inside EACH OBB matches `base.apk`.
  4. Extracts `<AppPath>/assets/bin/Data/Managed` to `<FilesDir>/il2cpp` during `UnityInitApplication`.
  5. Searches all mounted archives in `ZipCentralDirectoryWrapper::FindCentralDirectory`.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import ctypes
import json
import os
import struct
import time
import zipfile
from pathlib import Path

# Standard ZIP32 uses unsigned 32-bit offsets/sizes up to 4 GiB - 2 (0xFFFFFFFE),
# which Unity 2022.3.62f2 libunity.so (`zip::ReadEOCD` / `ldr w1`) reads natively.
# Python's default ZIP64_LIMIT is 2 GiB - 1; raise it to standard ZIP32 max so
# 3.2-3.4 GB OBBs emit pure ZIP32 (zero ZIP64 records).
zipfile.ZIP64_LIMIT = 0xFFFFFFFE

DEFAULT_OBB_GUID = "5363686564756c65495265636f6d7031"  # 32-char hex GUID ("ScheduleIRecomp1")
ANDROID_BUILD_TARGET = 13  # Unity BuildTarget.Android
GFX_RENDERER_VULKAN = 21   # Unity GfxDeviceRenderer::kGfxRendererVulkan

# Files routed into patch.1.com.schedule1.recomp.obb so BOTH main and patch stay strictly < 4 GB (ZIP32!)
PATCH_OBB_FILES = {
    "level1",
    "level1.resS",
    "sharedassets1.assets",
    "sharedassets1.assets.resS",
    "sharedassets1.resource",
}


def maybe_patch_serialized_file_for_android(src: Path) -> bytes | None:
    """If `src` is a Unity SerializedFile v22 built for Windows (5 or 19), return a
    byte-identical copy with header m_TargetPlatform patched to Android (13), and
    for `globalgamemanagers` patch BuildSettings.m_GraphicsAPIs [D3D11(2)] -> [Vulkan(21)].
    Returns None if file is not a SerializedFile v22 needing patching (stream directly).
    """
    name = src.name
    if name.endswith((".resS", ".resource", ".dat", ".json", ".config", ".info", ".xml", ".dll")):
        return None
    sz = src.stat().st_size
    if sz < 64 or sz > 600 * 1024 * 1024:
        return None
    with open(src, "rb") as f:
        hdr = f.read(128)
    ver = struct.unpack_from(">I", hdr, 8)[0]
    endian = hdr[16]
    if ver != 22 or endian != 0:
        return None
    nul = hdr.find(b"\x00", 48)
    if nul < 52 or nul + 5 > len(hdr):
        return None
    uver = hdr[48:nul]
    if not uver.startswith(b"2022."):
        return None
    tp_off = nul + 1
    tp = struct.unpack_from("<i", hdr, tp_off)[0]
    if tp not in (5, 19):
        return None

    buf = bytearray(src.read_bytes())
    struct.pack_into("<i", buf, tp_off, ANDROID_BUILD_TARGET)

    if name == "globalgamemanagers":
        # Parse object table to locate BuildSettings (classID == 141) and switch D3D11 (2) -> Vulkan (21)
        _, _, data_off = struct.unpack_from(">IQQ", buf, 20)
        off = tp_off + 4 + 1  # skip targetPlatform + enableTypeTree
        type_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        types = []
        for _ in range(type_cnt):
            cid = struct.unpack_from("<i", buf, off)[0]
            off += 4 + 1 + 2  # cid, isStripped, scriptTypeIndex
            if cid == 114:
                off += 16
            off += 16  # oldTypeHash
            types.append(cid)
        obj_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(obj_cnt):
            off = (off + 3) & ~3
            pid, byte_start, byte_size, type_idx = struct.unpack_from("<qqIi", buf, off)
            off += 24
            cid = types[type_idx]
            if cid == 141 and byte_size >= 8:
                api_off = data_off + byte_start + byte_size - 8
                cnt, api0 = struct.unpack_from("<II", buf, api_off)
                if cnt == 1 and api0 == 2:
                    struct.pack_into("<I", buf, api_off + 4, GFX_RENDERER_VULKAN)
            elif cid == 47 and pid == 12 and byte_size >= 776:
                # QualitySettings:
                # 1) Default curQuality=0 ('Low') -> 2 ('High')
                # 2) Raise built-in shadowDistance (+20: 20/20/40/40 -> 180.0) and Low lodBias (+84: 0.85 -> 1.15)
                #    across all 4 quality levels so no script or LOD cutoff clips shadows/meshes early.
                q0 = data_off + byte_start
                if struct.unpack_from("<i", buf, q0)[0] == 0:
                    struct.pack_into("<i", buf, q0, 2)
                for after_name in (16, 208, 396, 588):
                    struct.pack_into("<f", buf, q0 + after_name + 20, 180.0)
                    cur_lod = struct.unpack_from("<f", buf, q0 + after_name + 84)[0]
                    if cur_lod < 1.15:
                        struct.pack_into("<f", buf, q0 + after_name + 84, 1.15)

    elif name == "globalgamemanagers.assets":
        # 1) Switch URP UniversalRendererData ("Deferred Renderer", pid=4917) from Deferred(1) -> Forward(0),
        #    enable NativeRenderPass (Vulkan TBDR subpasses) & defer CopyDepth after transparents.
        # 2) Disable Deferred/Compute/PostProcess/Full-Screen-Blit RendererFeatures unnecessary on mobile Forward Vulkan:
        #    - pid=4929 VFXRainFeature (act_off=48): eliminates 5x/frame WetMaskShader.compute SEH exceptions!
        #    - pid=4933 ScreenSpaceAmbientOcclusion (act_off=60): Deferred G-buffer SSAO crushes shadows black!
        #    - pid=4934 DecalRendererFeature (act_off=52): Deferred DBuffer decals
        #    - pid=4912 GodRaysRenderFeature (act_off=52): heavy raymarch + skybox box artifact
        #    - pid=4911 Beautify (act_off=40): aggressive post-process color/contrast/bloom override
        #    - pid=4910 GrabScreenFeature (act_off=52): redundant full-screen 1080p color blit every frame
        #    - pid=4909 LiquidVolumeDepthPrePassRenderFeature (act_off=60): redundant extra depth prepass every frame
        #    (Keep pid=4930 URPOutlineFeature & pid=4932 StylizedWaterRenderFeature active!)
        disable_features = {
            4929: 48,  # VFXRainFeature
            4933: 60,  # ScreenSpaceAmbientOcclusion
            4934: 52,  # DecalRendererFeature
            4912: 52,  # GodRaysRenderFeature
            4911: 40,  # Beautify
            4910: 52,  # GrabScreenFeature
            4909: 60,  # LiquidVolumeDepthPrePassRenderFeature
        }
        _, _, data_off = struct.unpack_from(">IQQ", buf, 20)
        off = tp_off + 4 + 1  # skip targetPlatform + enableTypeTree
        type_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(type_cnt):
            cid = struct.unpack_from("<i", buf, off)[0]
            off += 4 + 1 + 2
            if cid == 114:
                off += 16
            off += 16
        obj_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(obj_cnt):
            off = (off + 3) & ~3
            pid, byte_start, byte_size, _ = struct.unpack_from("<qqIi", buf, off)
            off += 24
            if pid == 4917 and byte_size == 560:
                rm_off = data_off + byte_start + 540
                if struct.unpack_from("<I", buf, rm_off)[0] == 1:
                    struct.pack_into("<I", buf, rm_off, 0)
                # Disable PostProcessData (LutBuilderHdr / UberPost) to eliminate LUT shadow crushing
                pp_off = data_off + byte_start + 308
                if struct.unpack_from("<iq", buf, pp_off) == (0, 4926):
                    struct.pack_into("<iq", buf, pp_off, 0, 0)
            elif pid in (4920, 4921, 4922, 4923) and byte_size >= 290:
                # UniversalRenderPipelineAsset (URP_0Low..3Ultra):
                # 1) Mobile TBDR efficiency + higher visual quality:
                #    - Disable unused 64-bit HDR (no PostProcessData) -> 32-bit RGBA8_SRGB (2x less VRAM & bandwidth)
                #    - Enable 2x hardware MSAA (resolves on-chip in Adreno GMEM for smooth aliasing-free edges!)
                #    - Disable global OpaqueTexture copy (eliminates full-screen 1080p CopyColor blit every frame)
                #    - Disable LODCrossFade double-rendering, DynamicBatching (SRP Batcher active), LightCookies
                #    - Set StoreActionsOptimization=Discard(1) & UseFastSRGBLinearConversion=1 for Adreno TBDR
                #    - Trim AdditionalLightsShadowmap (1024) & CookieResolution (512) to save ~27 MB VRAM
                # 2) Forward AdditionalLights (PerPixel / 8 per object) + crisp 180m 2048px soft PCF shadows.
                o0 = data_off + byte_start
                nlen = struct.unpack_from("<i", buf, o0 + 28)[0]
                p0 = 32 + ((nlen + 3) & ~3)
                struct.pack_into("<i", buf, o0 + p0 + 72, 0)       # m_RequireOpaqueTexture = false
                struct.pack_into("<i", buf, o0 + p0 + 84, 0)       # m_SupportsHDR = false (32-bit SDR)
                struct.pack_into("<i", buf, o0 + p0 + 92, 1)       # m_MSAA = 1x (PC shaders lack Texture2DMS variants)
                struct.pack_into("<i", buf, o0 + p0 + 112, 0)      # m_EnableLODCrossFade = false
                struct.pack_into("<i", buf, o0 + p0 + 132, 2048)   # m_MainLightShadowmapResolution
                struct.pack_into("<i", buf, o0 + p0 + 136, 2)      # m_AdditionalLightsRenderingMode = PerPixel
                struct.pack_into("<i", buf, o0 + p0 + 140, 8)      # m_AdditionalLightsPerObjectLimit = 8
                struct.pack_into("<i", buf, o0 + p0 + 148, 1024)   # m_AdditionalLightsShadowmapResolution (1024)
                struct.pack_into("<f", buf, o0 + p0 + 172, 180.0)  # m_ShadowDistance (full Hyland Point range)
                struct.pack_into("<i", buf, o0 + p0 + 176, 3)      # m_ShadowCascadeCount = 3
                struct.pack_into("<ff", buf, o0 + p0 + 184, 0.14, 0.40)  # m_Cascade3Split (25m / 72m / 180m)
                struct.pack_into("<f", buf, o0 + p0 + 204, 0.12)   # m_CascadeBorder (fade only past 158m)
                struct.pack_into("<f", buf, o0 + p0 + 208, 0.65)   # m_ShadowDepthBias (balanced for far cascades)
                struct.pack_into("<f", buf, o0 + p0 + 212, 0.45)   # m_ShadowNormalBias (clean close + far)
                buf[o0 + p0 + 216] = 1                             # m_SoftShadowsSupported = true
                soft_q = 3 if pid == 4923 else 2                   # Medium (5x5 PCF) / High on Ultra
                struct.pack_into("<i", buf, o0 + p0 + 228, soft_q)
                struct.pack_into("<i", buf, o0 + p0 + 232, 512)    # m_AdditionalLightsCookieResolution (512)
                struct.pack_into("<i", buf, o0 + p0 + 244, 0)      # m_SupportsDynamicBatching = false (SRP Batcher on)
                struct.pack_into("<i", buf, o0 + p0 + 252, 0)      # m_SupportsLightCookies = false
                struct.pack_into("<i", buf, o0 + p0 + 264, 1)      # m_StoreActionsOptimization = Discard
                struct.pack_into("<i", buf, o0 + p0 + 284, 1)      # m_UseFastSRGBLinearConversion = true
            elif pid in disable_features and byte_size > disable_features[pid]:
                act_off = data_off + byte_start + disable_features[pid]
                if buf[act_off] == 1:
                    buf[act_off] = 0

    elif name == "level0":
        # Fix Main Menu (Menu.unity) studio lighting on Android Vulkan:
        # 1) Clear m_LightmapIndex -> 0xFFFF on all 104 baked MeshRenderers (Plane, 97 RV parts, 6 Rig parts)
        #    so they use the scene's LightProbes + URP realtime lighting instead of black baked lightmaps.
        # 2) Promote the 3 original Baked studio lights to Realtime (m_Lightmapping=4) with URP-calibrated
        #    intensities matching the original PC baked lightmap irradiance (Lightmap-0/1):
        #    - pid=34468 'Spot Light'  (overhead cool-blue spotlight @ y=8.39m)
        #    - pid=34469 'CabinLight'  (warm RV front cabin point light)
        #    - pid=34472 'PurpleLight' (vivid purple RV interior/doorway glow)
        studio_lights = {
            # pid: (intensity, inner_spot_angle_or_None, shadow_type_or_None)
            34468: (14.0, 0.0, None),   # Spot Light (cool blue overhead, soft cone + Soft shadows)
            34469: (1.2, None, 0),      # CabinLight (warm front cab)
            34472: (1.2, None, 0),      # PurpleLight (purple interior spill; Point Light (1) already casts shadow)
        }
        _, _, data_off = struct.unpack_from(">IQQ", buf, 20)
        off = tp_off + 4 + 1
        type_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        types = []
        for _ in range(type_cnt):
            cid = struct.unpack_from("<i", buf, off)[0]
            off += 7
            if cid == 114:
                off += 16
            off += 16
            types.append(cid)
        obj_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(obj_cnt):
            off = (off + 3) & ~3
            pid, byte_start, byte_size, tidx = struct.unpack_from("<qqIi", buf, off)
            off += 24
            cid = types[tidx]
            o0 = data_off + byte_start
            if cid == 23 and byte_size >= 36:
                lm_idx = struct.unpack_from("<H", buf, o0 + 32)[0]
                if lm_idx != 0xFFFF:
                    struct.pack_into("<H", buf, o0 + 32, 0xFFFF)
            elif cid == 108 and pid in studio_lights and byte_size >= 220:
                new_int, new_ispot, new_sh = studio_lights[pid]
                struct.pack_into("<f", buf, o0 + 40, new_int)
                if new_ispot is not None:
                    struct.pack_into("<f", buf, o0 + 52, new_ispot)
                if new_sh is not None:
                    struct.pack_into("<i", buf, o0 + 60, new_sh)
                # Switch m_BakingOutput (+172) & m_Lightmapping (+216) from Baked(2) -> Realtime(4)
                struct.pack_into("<5i", buf, o0 + 172, -1, -1, 4, 2, 0)
                struct.pack_into("<i", buf, o0 + 216, 4)

    elif name in ("level1", "level2"):
        # 1) Disable Volumetric Fog Manager & Volume GameObjects (Deferred-only raymarcher box in sky).
        # 2) In level1 (Hyland Point):
        #    - Terrain pid=458061 ('Main Terrain'): clear m_DrawInstanced (+73 -> 0) so Unity builds a standard
        #      CPU terrain mesh instead of invisible GPU-instanced heightmap patches (restores entire ground!).
        #    - GO pid=95999 ('InstancedMapTrees', root GO): activate (+58 -> 1) so all 2,621 pine trees render
        #      directly as standard MeshRenderers (paired with resources.assets Mat 140/141 URP/Lit patch).
        #    - MB pid=493526 ('InstancingManager') & pid=480439 ('InstancingBaker'): disable (+12 -> 0) to
        #      eliminate ComputeShader::FindKernel exceptions and redundant instancing overhead.
        disable_gos = {83935: 62, 88480: 86} if name == "level1" else {454: 86, 702: 62}
        enable_gos = {95999: 58} if name == "level1" else {}
        disable_mbs = {493526, 480439} if name == "level1" else set()
        _, _, data_off = struct.unpack_from(">IQQ", buf, 20)
        off = tp_off + 4 + 1
        type_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        types = []
        for _ in range(type_cnt):
            cid = struct.unpack_from("<i", buf, off)[0]
            off += 7
            if cid == 114:
                off += 16
            off += 16
            types.append(cid)
        obj_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(obj_cnt):
            off = (off + 3) & ~3
            pid, byte_start, byte_size, tidx = struct.unpack_from("<qqIi", buf, off)
            off += 24
            if pid in disable_gos and byte_size > disable_gos[pid]:
                act_off = data_off + byte_start + disable_gos[pid]
                if buf[act_off] == 1:
                    buf[act_off] = 0
            elif pid in enable_gos and byte_size > enable_gos[pid]:
                act_off = data_off + byte_start + enable_gos[pid]
                if buf[act_off] == 0:
                    buf[act_off] = 1
            elif name == "level1" and pid == 458061 and byte_size >= 76:
                # Terrain 'Main Terrain': m_DrawInstanced @ +73 -> 0, balanced heightmapPixelError (+52: 80 -> 65)
                # (25.0 caused ~10x CPU terrain tessellation cost on UnityMain; 65.0 is sharper than PC 80.0 & fast!)
                buf[data_off + byte_start + 73] = 0
                struct.pack_into("<f", buf, data_off + byte_start + 52, 65.0)
            elif pid in disable_mbs and byte_size >= 16:
                buf[data_off + byte_start + 12] = 0
            elif name == "level1" and types[tidx] == 114 and byte_size >= 28:
                # Disable all 5,242 unused InstanceWorldObject MonoBehaviours (script=(1, 3033))
                # since InstancingManager is disabled; removes 5,242 dead managed scripts from UnityMain!
                o0 = data_off + byte_start
                if struct.unpack_from("<iq", buf, o0 + 16) == (1, 3033):
                    buf[o0 + 12] = 0

    elif name == "resources.assets":
        # Swap PineTree materials pid=140 ('InstancedTree_LOD0') & pid=141 ('InstancedTree_LOD1') from
        # Deferred GBuffer-only Shader (0, 922) ('Custom/InstancedLitBase_Deferred') to Forward
        # URP/Lit (3, 3780) with _ALPHATEST_ON + _NORMALMAP + TransparentCutout (RQ=2450, _Cutoff=0.225),
        # restoring crisp alpha-clipped 3D pine foliage on all 2,621 Hyland Point trees.
        def _wstr(out: bytearray, s: str):
            b = s.encode("utf-8")
            out.extend(struct.pack("<i", len(b)))
            out.extend(b)
            if len(b) & 3:
                out.extend(b"\x00" * (4 - (len(b) & 3)))

        def _patch_tree_mat(mat_bytes: bytes) -> bytes:
            p = 0
            nl = struct.unpack_from("<i", mat_bytes, p)[0]
            mname = mat_bytes[p + 4 : p + 4 + nl].decode("utf-8")
            p += 4 + ((nl + 3) & ~3)
            # Skip old shader (12) + validKeywords + invalidKeywords
            p += 12
            for _ in range(2):
                cnt = struct.unpack_from("<i", mat_bytes, p)[0]
                p += 4
                for _ in range(cnt):
                    l = struct.unpack_from("<i", mat_bytes, p)[0]
                    p += 4 + ((l + 3) & ~3)
            lm_flags = struct.unpack_from("<I", mat_bytes, p)[0]
            en_inst, ds_gi = mat_bytes[p + 4], mat_bytes[p + 5]
            p += 12  # lmFlags(4) + flags(4) + old customRenderQueue(4)
            # Skip old stringTagMap & disabledPasses
            stmc = struct.unpack_from("<i", mat_bytes, p)[0]
            p += 4
            for _ in range(stmc):
                for _ in range(2):
                    l = struct.unpack_from("<i", mat_bytes, p)[0]
                    p += 4 + ((l + 3) & ~3)
            dpc = struct.unpack_from("<i", mat_bytes, p)[0]
            p += 4
            for _ in range(dpc):
                l = struct.unpack_from("<i", mat_bytes, p)[0]
                p += 4 + ((l + 3) & ~3)
            # Copy m_SavedProperties, patching _AlphaClip -> 1.0 and _Cutoff -> 0.225 in-place
            saved = bytearray(mat_bytes[p:])
            sp = 0
            tec = struct.unpack_from("<i", saved, sp)[0]
            sp += 4
            for _ in range(tec):
                l = struct.unpack_from("<i", saved, sp)[0]
                sp += 4 + ((l + 3) & ~3) + 28
            ic = struct.unpack_from("<i", saved, sp)[0]
            sp += 4
            for _ in range(ic):
                l = struct.unpack_from("<i", saved, sp)[0]
                sp += 4 + ((l + 3) & ~3) + 4
            fc = struct.unpack_from("<i", saved, sp)[0]
            sp += 4
            for _ in range(fc):
                l = struct.unpack_from("<i", saved, sp)[0]
                k = saved[sp + 4 : sp + 4 + l].decode("utf-8", "replace")
                sp += 4 + ((l + 3) & ~3)
                if k == "_AlphaClip":
                    struct.pack_into("<f", saved, sp, 1.0)
                elif k == "_Cutoff":
                    struct.pack_into("<f", saved, sp, 0.225)
                elif k == "_Cull":
                    struct.pack_into("<f", saved, sp, 0.0)
                elif k in ("_Smoothness", "_SpecularHighlights"):
                    struct.pack_into("<f", saved, sp, 0.0)
                sp += 4
            # Patch _BaseColor / _Color to Schedule I's natural evergreen pine shade
            # (original Custom/InstancedLitBase_Deferred darkened raw bright Tex 219 via _HSL L=-0.80)
            cc = struct.unpack_from("<i", saved, sp)[0]
            sp += 4
            for _ in range(cc):
                l = struct.unpack_from("<i", saved, sp)[0]
                k = saved[sp + 4 : sp + 4 + l].decode("utf-8", "replace")
                sp += 4 + ((l + 3) & ~3)
                if k in ("_BaseColor", "_Color"):
                    struct.pack_into("<4f", saved, sp, 0.48, 0.56, 0.44, 1.0)
                sp += 16

            out = bytearray()
            _wstr(out, mname)
            out.extend(struct.pack("<iq", 3, 3780))  # Universal Render Pipeline/Lit
            # m_ValidKeywords: _ALPHATEST_ON, _NORMALMAP
            out.extend(struct.pack("<i", 2))
            _wstr(out, "_ALPHATEST_ON")
            _wstr(out, "_NORMALMAP")
            # m_InvalidKeywords: empty
            out.extend(struct.pack("<i", 0))
            out.extend(struct.pack("<IBBBB", lm_flags, en_inst, ds_gi, 0, 0))
            out.extend(struct.pack("<i", 2450))  # m_CustomRenderQueue = AlphaTest
            # m_StringTagMap: RenderType -> TransparentCutout
            out.extend(struct.pack("<i", 1))
            _wstr(out, "RenderType")
            _wstr(out, "TransparentCutout")
            # disabledShaderPasses: empty
            out.extend(struct.pack("<i", 0))
            out.extend(saved)
            return bytes(out)

        _, _, data_off = struct.unpack_from(">IQQ", buf, 20)
        off = tp_off + 4 + 1
        type_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(type_cnt):
            cid = struct.unpack_from("<i", buf, off)[0]
            off += 7
            if cid == 114:
                off += 16
            off += 16
        obj_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        patched_mats = 0
        for _ in range(obj_cnt):
            off = (off + 3) & ~3
            entry_off = off
            pid, byte_start, byte_size, _ = struct.unpack_from("<qqIi", buf, off)
            off += 24
            if pid in (140, 141) and byte_size >= 1000:
                o0 = data_off + byte_start
                new_mat = _patch_tree_mat(bytes(buf[o0 : o0 + byte_size]))
                if len(buf) & 7:
                    buf.extend(b"\x00" * (8 - (len(buf) & 7)))
                new_bs = len(buf) - data_off
                buf.extend(new_mat)
                struct.pack_into("<qI", buf, entry_off + 8, new_bs, len(new_mat))
                patched_mats += 1
                if patched_mats == 2:
                    break
        if patched_mats:
            struct.pack_into(">Q", buf, 24, len(buf))

    elif name == "sharedassets1.assets":
        # 1) Swap Material pid=837 ('StylizedWater2_Ocean - Copy') from Tessellation shader (0, 4332)
        #    to non-tessellation Vulkan shader (5, 3757) ('Stylized Water 2/Standard'), eliminating all
        #    632 AdrenoVK 'v5_v_loc5 not declared' linker errors and restoring ocean/river water.
        # 2) Fix skybox distant mountain wraparound (Mat 688 'mountains background mat') and all flat
        #    cutout signs, crosswalks, parking lines, chainlink fences, graffiti & billboards (82 total
        #    URP/Lit rq=2450 _ALPHATEST_ON materials in sharedassets1.assets):
        #    Adreno 830 Vulkan fails to discard fragments on dxbc2spirv-translated URP/Lit OpKill
        #    variants, turning mountains wraparound into giant solid dark-grey curved walls across the
        #    sky and signs/crosswalks into solid opaque rectangles. Converting these flat/single-sided
        #    cutout materials to SrcAlpha/OneMinusSrcAlpha blending (_Surface=1, _SrcBlend=5,
        #    _DstBlend=10, _ZWrite=0, _AlphaToMask=0) while keeping rq=2450 (draws after opaques,
        #    before transparent windows/clouds at rq=3000) restores crisp mountain silhouettes, clean
        #    blue sky & clouds, legible shop signs, crosswalk stripes, graffiti, and fences without
        #    touching solid 3D props (preserve _ZWrite=1 on pids 71/891/897/927/928/931/987).
        SOLID_3D_PROP_PIDS = {71, 891, 897, 927, 928, 931, 987}
        _, _, data_off = struct.unpack_from(">IQQ", buf, 20)
        off = tp_off + 4 + 1
        type_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        types = []
        for _ in range(type_cnt):
            cid = struct.unpack_from("<i", buf, off)[0]
            off += 7
            if cid == 114:
                off += 16
            off += 16
            types.append(cid)
        obj_cnt = struct.unpack_from("<i", buf, off)[0]
        off += 4
        for _ in range(obj_cnt):
            off = (off + 3) & ~3
            pid, byte_start, byte_size, tidx = struct.unpack_from("<qqIi", buf, off)
            off += 24
            if types[tidx] != 21 or byte_size < 44:
                continue
            o0 = data_off + byte_start
            if pid == 837:
                s_off = o0 + 32
                fid, spid = struct.unpack_from("<iq", buf, s_off)
                if fid == 0 and spid == 4332:
                    struct.pack_into("<iq", buf, s_off, 5, 3757)
            # Parse Material header to identify URP/Lit (5, 3780) rq=2450 _ALPHATEST_ON cutouts
            p = o0
            end = o0 + byte_size
            nl = struct.unpack_from("<i", buf, p)[0]
            p += 4 + ((nl + 3) & ~3)
            sfid, spid = struct.unpack_from("<iq", buf, p)
            p += 12
            has_alphatest = False
            for kwi in range(2):  # validKeywords, invalidKeywords
                cnt = struct.unpack_from("<i", buf, p)[0]
                p += 4
                for _ in range(cnt):
                    l = struct.unpack_from("<i", buf, p)[0]
                    if kwi == 0 and buf[p + 4 : p + 4 + l] == b"_ALPHATEST_ON":
                        has_alphatest = True
                    p += 4 + ((l + 3) & ~3)
            p += 8  # lmFlags(4) + flags(4)
            rq = struct.unpack_from("<i", buf, p)[0]
            p += 4
            convert_alpha_blend = (
                sfid == 5 and spid == 3780 and rq == 2450 and has_alphatest and pid not in SOLID_3D_PROP_PIDS
            )
            stmc = struct.unpack_from("<i", buf, p)[0]
            p += 4
            for _ in range(stmc):
                for _ in range(2):
                    l = struct.unpack_from("<i", buf, p)[0]
                    p += 4 + ((l + 3) & ~3)
            dpc = struct.unpack_from("<i", buf, p)[0]
            p += 4
            for _ in range(dpc):
                l = struct.unpack_from("<i", buf, p)[0]
                p += 4 + ((l + 3) & ~3)
            tec = struct.unpack_from("<i", buf, p)[0]
            p += 4
            for _ in range(tec):
                l = struct.unpack_from("<i", buf, p)[0]
                p += 4 + ((l + 3) & ~3) + 28
            ic = struct.unpack_from("<i", buf, p)[0]
            p += 4
            for _ in range(ic):
                l = struct.unpack_from("<i", buf, p)[0]
                p += 4 + ((l + 3) & ~3) + 4
            fc = struct.unpack_from("<i", buf, p)[0]
            p += 4
            for _ in range(fc):
                if p + 4 > end:
                    break
                l = struct.unpack_from("<i", buf, p)[0]
                k = buf[p + 4 : p + 4 + l]
                p += 4 + ((l + 3) & ~3)
                if p + 4 <= end:
                    if k == b"_AlphaToMask":
                        if struct.unpack_from("<f", buf, p)[0] > 0.0:
                            struct.pack_into("<f", buf, p, 0.0)
                    elif convert_alpha_blend:
                        if k == b"_Surface":
                            struct.pack_into("<f", buf, p, 1.0)
                        elif k == b"_SrcBlend":
                            struct.pack_into("<f", buf, p, 5.0)
                        elif k == b"_DstBlend":
                            struct.pack_into("<f", buf, p, 10.0)
                        elif k == b"_ZWrite":
                            struct.pack_into("<f", buf, p, 0.0)
                p += 4

    return bytes(buf)


def build_split_obbs(
    game_data_dir: Path,
    patched_dir: Path | None,
    out_dir: Path,
    package: str = "com.schedule1.recomp",
    version_code: int = 1,
    obb_guid: str = DEFAULT_OBB_GUID,
    include_streaming_assets: bool = True,
    main_only: bool = False,
    patch_only: bool = False,
) -> dict:
    t0 = time.time()
    if not (game_data_dir / "globalgamemanagers").exists():
        raise FileNotFoundError(f"Not a valid Schedule I_Data dir: {game_data_dir}")

    patched_map: dict[str, Path] = {}
    if patched_dir and patched_dir.is_dir():
        for p in patched_dir.rglob("*"):
            if p.is_file():
                patched_map[p.relative_to(patched_dir).as_posix()] = p

    out_dir.mkdir(parents=True, exist_ok=True)
    main_obb = out_dir / f"main.{version_code}.{package}.obb"
    patch_obb = out_dir / f"patch.{version_code}.{package}.obb"

    main_count = 0
    patch_count = 0
    patched_used: list[str] = []

    guid_bytes = obb_guid.encode("ascii")

    # Collect entries and sort small files first so the largest .resS file is placed last
    # (keeping every entry's local_header_offset well below 2 GiB!).
    main_entries: list[tuple[int, Path, str]] = []
    patch_entries: list[tuple[int, Path, str]] = []

    for root, dirs, files in os.walk(game_data_dir):
        rel_root = Path(root).relative_to(game_data_dir)
        if rel_root.parts and rel_root.parts[0] == "Plugins":
            continue
        if not include_streaming_assets and rel_root.parts and rel_root.parts[0] == "StreamingAssets":
            continue
        dirs.sort()
        for fname in sorted(files):
            src = Path(root) / fname
            rel = rel_root / fname
            rel_posix = rel.as_posix()
            if rel_posix in patched_map:
                src = patched_map[rel_posix]
                patched_used.append(rel_posix)

            sz = src.stat().st_size
            arcname = f"assets/bin/Data/{rel_posix}"

            if rel_root.parts and rel_root.parts[0] == "il2cpp_data":
                sub_rel = Path(*rel.parts[1:]).as_posix()
                managed_arc = f"assets/bin/Data/Managed/{sub_rel}"
                main_entries.append((sz, src, managed_arc))
                main_entries.append((sz, src, arcname))
                patch_entries.append((sz, src, managed_arc))
                continue

            # Android libunity.so looks for "Data/unity default resources" (at assets/bin/Data/unity default resources),
            # whereas Windows puts it in Resources/unity default resources. Provide it at BOTH paths!
            if rel_posix == "Resources/unity default resources":
                main_entries.append((sz, src, "assets/bin/Data/unity default resources"))

            if rel_root == Path(".") and fname in PATCH_OBB_FILES:
                patch_entries.append((sz, src, arcname))
            else:
                main_entries.append((sz, src, arcname))

    # Include extra sidecar files present in patched_dir (e.g. sharedassets0.assets.resL for RGBAHalf lightmaps)
    packed_rels = {arcname for _, _, arcname in main_entries} | {arcname for _, _, arcname in patch_entries}
    for rel_posix, p in sorted(patched_map.items()):
        arcname = f"assets/bin/Data/{rel_posix}"
        if arcname not in packed_rels:
            main_entries.append((p.stat().st_size, p, arcname))
            patched_used.append(rel_posix)

    main_entries.sort(key=lambda x: (x[0], x[2]))
    patch_entries.sort(key=lambda x: (x[0], x[2]))

    # allowZip64=False strictly enforces pure ZIP32 (< 4 GiB) compatibility with libunity.so!
    android_patched: list[str] = []
    if not patch_only:
        with zipfile.ZipFile(main_obb, "w", compression=zipfile.ZIP_STORED, allowZip64=False) as zmain:
            zmain.writestr("unity_obb_guid", guid_bytes)
            zmain.writestr("assets/bin/Data/unity_app_guid", guid_bytes)
            for _, src, arcname in main_entries:
                patched_bytes = maybe_patch_serialized_file_for_android(src)
                if patched_bytes is not None:
                    zmain.writestr(arcname, patched_bytes, compress_type=zipfile.ZIP_STORED)
                    android_patched.append(src.name)
                else:
                    zmain.write(src, arcname, compress_type=zipfile.ZIP_STORED)
                main_count += 1

    if not main_only:
        with zipfile.ZipFile(patch_obb, "w", compression=zipfile.ZIP_STORED, allowZip64=False) as zpatch:
            zpatch.writestr("unity_obb_guid", guid_bytes)
            zpatch.writestr("assets/bin/Data/unity_app_guid", guid_bytes)
            for _, src, arcname in patch_entries:
                patched_bytes = maybe_patch_serialized_file_for_android(src)
                if patched_bytes is not None:
                    zpatch.writestr(arcname, patched_bytes, compress_type=zipfile.ZIP_STORED)
                    android_patched.append(src.name)
                else:
                    zpatch.write(src, arcname, compress_type=zipfile.ZIP_STORED)
                patch_count += 1

    return {
        "main_obb": str(main_obb),
        "main_obb_bytes": main_obb.stat().st_size,
        "main_files_packed": main_count,
        "patch_obb": str(patch_obb),
        "patch_obb_bytes": patch_obb.stat().st_size if patch_obb.exists() else 0,
        "patch_files_packed": patch_count,
        "zip32_verified": (main_obb.stat().st_size < 0xFFFFFFFF and (not patch_obb.exists() or patch_obb.stat().st_size < 0xFFFFFFFF)),
        "patched_vulkan_assets": sorted(set(patched_used)),
        "android_target_patched": sorted(set(android_patched)),
        "obb_guid": obb_guid,
        "elapsed_sec": round(time.time() - t0, 2),
    }


def _load_liblz4():
    lib = ctypes.CDLL("liblz4.so.1")
    lib.LZ4_compressBound.argtypes = [ctypes.c_int]
    lib.LZ4_compressBound.restype = ctypes.c_int
    lib.LZ4_compress_HC.argtypes = [
        ctypes.c_char_p,
        ctypes.c_char_p,
        ctypes.c_int,
        ctypes.c_int,
        ctypes.c_int,
    ]
    lib.LZ4_compress_HC.restype = ctypes.c_int
    return lib


def build_unityfs_data_archive(
    nodes_spec: list[tuple[str, bytes | Path, int]],
    out_path: Path,
    block_size: int = 128 * 1024,
    hc_level: int = 9,
    workers: int = 12,
    aliases: list[tuple[str, str]] | None = None,
) -> dict:
    """Write a native Unity 2022.3.62f2 `data.unity3d` (`UnityFS` v6, LZ4HC 128 KB blocks)
    archive that libunity.so mounts automatically via MountDataArchive -> MountDataFolderFileSystem.

    `nodes_spec`: list of (node_path_rel_to_Data, bytes_or_Path, node_flags)
      node_flags: 4 for serialized files, 0 for raw/.resS streams.
    `aliases`: optional list of (alias_path, target_node_path) sharing the exact same (offset, size, flags).
    """
    t0 = time.time()
    liblz4 = _load_liblz4()
    bound = liblz4.LZ4_compressBound(block_size)

    # Compute virtual stream layout (offset, size, flags, path) for every node.
    # Each node starts at a block boundary so no node shares a block unnecessarily (clean caching).
    dir_nodes: list[tuple[int, int, int, str]] = []
    node_map: dict[str, tuple[int, int, int]] = {}
    file_jobs: list[tuple[str, bytes | Path, int]] = []
    voff = 0
    for rel_path, src, nflags in nodes_spec:
        sz = len(src) if isinstance(src, (bytes, bytearray)) else src.stat().st_size
        dir_nodes.append((voff, sz, nflags, rel_path))
        node_map[rel_path] = (voff, sz, nflags)
        file_jobs.append((rel_path, src, sz))
        voff += sz

    if aliases:
        for alias_path, target_path in aliases:
            if target_path in node_map:
                toff, tsz, tflags = node_map[target_path]
                dir_nodes.append((toff, tsz, tflags, alias_path))

    # Compress blocks in parallel across chunks of 64 blocks (8 MB batches) while preserving exact stream order!
    def _compress_batch(raw_chunks: list[bytes]) -> list[tuple[int, int, int, bytes]]:
        dst = ctypes.create_string_buffer(bound)
        out: list[tuple[int, int, int, bytes]] = []
        for chunk in raw_chunks:
            ulen = len(chunk)
            clen = liblz4.LZ4_compress_HC(chunk, dst, ulen, bound, hc_level)
            if 0 < clen < ulen:
                out.append((ulen, clen, 3, dst.raw[:clen]))  # CompressionType::LZ4HC = 3
            else:
                out.append((ulen, ulen, 0, chunk))           # CompressionType::None  = 0
        return out

    # Stream through all input files into contiguous 128 KB blocks matching voff exactly
    def _iter_batches(batch_blocks: int = 64):
        buf = bytearray()
        batch: list[bytes] = []
        for _, src, _ in file_jobs:
            if isinstance(src, (bytes, bytearray)):
                mv = memoryview(src)
                pos = 0
                total = len(mv)
                while pos < total:
                    need = block_size - len(buf)
                    take = min(need, total - pos)
                    buf.extend(mv[pos : pos + take])
                    pos += take
                    if len(buf) == block_size:
                        batch.append(bytes(buf))
                        buf.clear()
                        if len(batch) >= batch_blocks:
                            yield batch
                            batch = []
            else:
                with open(src, "rb") as f:
                    while True:
                        need = block_size - len(buf)
                        chunk = f.read(need)
                        if not chunk:
                            break
                        buf.extend(chunk)
                        if len(buf) == block_size:
                            batch.append(bytes(buf))
                            buf.clear()
                            if len(batch) >= batch_blocks:
                                yield batch
                                batch = []
        if buf:
            batch.append(bytes(buf))
            buf.clear()
        if batch:
            yield batch

    # Write compressed blocks to a temporary payload file while recording block table entries
    payload_tmp = out_path.with_suffix(".payload.tmp")
    blocks_meta: list[tuple[int, int, int]] = []  # (uncomp_sz, comp_sz, flags)
    total_comp_data = 0
    total_uncomp_data = 0

    with open(payload_tmp, "wb") as pf:
        with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
            in_flight: list[concurrent.futures.Future] = []
            for batch in _iter_batches():
                in_flight.append(ex.submit(_compress_batch, batch))
                if len(in_flight) >= workers * 2:
                    done = in_flight.pop(0).result()
                    for ulen, clen, bflags, cdata in done:
                        blocks_meta.append((ulen, clen, bflags))
                        pf.write(cdata)
                        total_uncomp_data += ulen
                        total_comp_data += clen
            for fut in in_flight:
                for ulen, clen, bflags, cdata in fut.result():
                    blocks_meta.append((ulen, clen, bflags))
                    pf.write(cdata)
                    total_uncomp_data += ulen
                    total_comp_data += clen

    assert total_uncomp_data == voff, f"Stream size mismatch: {total_uncomp_data} != {voff}"

    # Build uncompressed BlocksAndDirectoryInfo (big-endian!)
    info = bytearray()
    info.extend(b"\x00" * 16)  # uncompressedDataHash
    info.extend(struct.pack(">I", len(blocks_meta)))
    for ulen, clen, bflags in blocks_meta:
        info.extend(struct.pack(">IIH", ulen, clen, bflags))
    info.extend(struct.pack(">I", len(dir_nodes)))
    for noff, nsz, nflags, npath in dir_nodes:
        info.extend(struct.pack(">QQI", noff, nsz, nflags))
        info.extend(npath.encode("utf-8") + b"\x00")

    raw_info = bytes(info)
    info_bound = liblz4.LZ4_compressBound(len(raw_info))
    info_dst = ctypes.create_string_buffer(info_bound)
    info_clen = liblz4.LZ4_compress_HC(raw_info, info_dst, len(raw_info), info_bound, hc_level)
    if 0 < info_clen < len(raw_info):
        comp_info = info_dst.raw[:info_clen]
        hdr_flags = 0x43  # kArchiveBlocksAndDirectoryInfoCombined (0x40) | LZ4HC (3)
    else:
        comp_info = raw_info
        hdr_flags = 0x40  # kArchiveBlocksAndDirectoryInfoCombined (0x40) | None (0)

    # UnityFS v6 header (strictly version 6 -> zero header padding ambiguity in libunity.so!)
    hdr_prefix = (
        b"UnityFS\x00"
        + struct.pack(">I", 6)
        + b"5.x.x\x00"
        + b"2022.3.62f2\x00"
    )
    header_size = len(hdr_prefix) + 8 + 4 + 4 + 4
    total_size = header_size + len(comp_info) + total_comp_data
    header = hdr_prefix + struct.pack(
        ">QIII", total_size, len(comp_info), len(raw_info), hdr_flags
    )

    with open(out_path, "wb") as outf:
        outf.write(header)
        outf.write(comp_info)
        with open(payload_tmp, "rb") as pf:
            while True:
                buf = pf.read(4 * 1024 * 1024)
                if not buf:
                    break
                outf.write(buf)
    payload_tmp.unlink(missing_ok=True)

    return {
        "archive": str(out_path),
        "raw_bytes": total_uncomp_data,
        "archive_bytes": total_size,
        "blocks": len(blocks_meta),
        "nodes": len(dir_nodes),
        "ratio_pct": round(100.0 * total_size / max(total_uncomp_data, 1), 2),
        "elapsed_sec": round(time.time() - t0, 2),
    }


def build_single_obb(
    game_data_dir: Path,
    patched_dir: Path | None,
    out_dir: Path,
    game_assembly_dll: Path | None = None,
    package: str = "com.schedule1.recomp",
    version_code: int = 1,
    obb_guid: str = DEFAULT_OBB_GUID,
    hc_level: int = 9,
) -> dict:
    """Package ALL Schedule I game data (all scenes, Vulkan shaders, textures, audio,
    StreamingAssets, global-metadata.dat, AND GameAssembly.dll) into ONE single
    ZIP32-compliant (< 4 GiB) Android OBB file: `main.<ver>.<pkg>.obb`!

    Core Unity data files (`globalgamemanagers*`, `level*`, `resources.*`, `sharedassets*.assets*`,
    `Resources/*`) are packed into a native `assets/bin/Data/data.unity3d` (`UnityFS` v6,
    128 KB LZ4HC random-access blocks) which `libunity.so` mounts natively via
    `MountDataArchive -> MountDataFolderFileSystem`.
    """
    t0 = time.time()
    if not (game_data_dir / "globalgamemanagers").exists():
        raise FileNotFoundError(f"Not a valid Schedule I_Data dir: {game_data_dir}")

    if game_assembly_dll is None:
        candidate = game_data_dir.parent / "GameAssembly.dll"
        if candidate.is_file():
            game_assembly_dll = candidate

    patched_map: dict[str, Path] = {}
    if patched_dir and patched_dir.is_dir():
        for p in patched_dir.rglob("*"):
            if p.is_file():
                patched_map[p.relative_to(patched_dir).as_posix()] = p

    out_dir.mkdir(parents=True, exist_ok=True)
    main_obb = out_dir / f"main.{version_code}.{package}.obb"
    data_unity3d = out_dir / ".data.unity3d.tmp"

    guid_bytes = obb_guid.encode("ascii")
    patched_used: list[str] = []
    android_patched: list[str] = []

    archive_nodes: list[tuple[str, bytes | Path, int]] = []
    direct_entries: list[tuple[int, Path, str, int]] = []  # (size, src, arcname, compress_type)
    packed_rels: set[str] = set()

    for root, dirs, files in os.walk(game_data_dir):
        rel_root = Path(root).relative_to(game_data_dir)
        if rel_root.parts and rel_root.parts[0] == "Plugins":
            continue
        dirs.sort()
        for fname in sorted(files):
            src = Path(root) / fname
            rel = rel_root / fname
            rel_posix = rel.as_posix()
            if rel_posix in patched_map:
                src = patched_map[rel_posix]
                patched_used.append(rel_posix)

            sz = src.stat().st_size
            arcname = f"assets/bin/Data/{rel_posix}"
            packed_rels.add(rel_posix)

            # 1) il2cpp_data -> Managed/ (ZIP_STORED directly in OBB so UnityInitApplication + our launcher read it)
            if rel_root.parts and rel_root.parts[0] == "il2cpp_data":
                sub_rel = Path(*rel.parts[1:]).as_posix()
                direct_entries.append((sz, src, f"assets/bin/Data/Managed/{sub_rel}", zipfile.ZIP_STORED))
                continue

            # 2) StreamingAssets -> ZIP_STORED directly in OBB (extracted once on first boot by Schedule1UnityActivity)
            if rel_root.parts and rel_root.parts[0] == "StreamingAssets":
                direct_entries.append((sz, src, arcname, zipfile.ZIP_STORED))
                continue

            # 3) FMOD audio .resource files (already Vorbis compressed) -> ZIP_STORED directly in OBB for zero-copy streaming
            if fname.endswith(".resource"):
                direct_entries.append((sz, src, arcname, zipfile.ZIP_STORED))
                continue

            # 4) All Unity serialized files + .resS streams -> data.unity3d (UnityFS LZ4HC 128 KB random-access blocks!)
            patched_bytes = maybe_patch_serialized_file_for_android(src)
            if patched_bytes is not None:
                android_patched.append(src.name)
                payload: bytes | Path = patched_bytes
            else:
                payload = src
            is_raw = fname.endswith((".resS", ".resource", ".dat", ".json", ".config", ".info", ".xml", ".dll"))
            nflags = 0 if is_raw else 4
            archive_nodes.append((rel_posix, payload, nflags))

    # Include extra sidecar files present in patched_dir (e.g. .resL)
    for rel_posix, p in sorted(patched_map.items()):
        if rel_posix not in packed_rels:
            archive_nodes.append((rel_posix, p, 0))
            patched_used.append(rel_posix)

    # Sort small files before huge .resS files inside data.unity3d for tight header/metadata locality
    archive_nodes.sort(key=lambda x: (len(x[1]) if isinstance(x[1], (bytes, bytearray)) else x[1].stat().st_size, x[0]))

    unityfs_info = build_unityfs_data_archive(
        archive_nodes,
        data_unity3d,
        hc_level=hc_level,
        aliases=[("unity default resources", "Resources/unity default resources")],
    )

    # Also embed GameAssembly.dll (DEFLATED ~25 MB) inside the SAME single OBB so zero separate files are needed!
    if game_assembly_dll and game_assembly_dll.is_file():
        direct_entries.append(
            (game_assembly_dll.stat().st_size, game_assembly_dll, "schedule1_recomp/GameAssembly.dll", zipfile.ZIP_DEFLATED)
        )

    # Place all smaller direct entries FIRST, and data.unity3d LAST so every entry's ZIP local_header_offset < 512 MB!
    direct_entries.sort(key=lambda x: (x[0], x[2]))

    file_count = 0
    with zipfile.ZipFile(main_obb, "w", compression=zipfile.ZIP_STORED, allowZip64=False) as zmain:
        zmain.writestr("unity_obb_guid", guid_bytes)
        zmain.writestr("assets/bin/Data/unity_app_guid", guid_bytes)
        for _, src, arcname, ctype in direct_entries:
            zmain.write(src, arcname, compress_type=ctype, compresslevel=6 if ctype == zipfile.ZIP_DEFLATED else None)
            file_count += 1
        zmain.write(data_unity3d, "assets/bin/Data/data.unity3d", compress_type=zipfile.ZIP_STORED)
        file_count += 1

    data_unity3d.unlink(missing_ok=True)
    obb_bytes = main_obb.stat().st_size

    return {
        "mode": "single_obb",
        "main_obb": str(main_obb),
        "main_obb_bytes": obb_bytes,
        "main_obb_gib": round(obb_bytes / (1024 ** 3), 3),
        "files_packed": file_count,
        "includes_game_assembly_dll": bool(game_assembly_dll and game_assembly_dll.is_file()),
        "data_unity3d": unityfs_info,
        "zip32_verified": obb_bytes < 0xFFFFFFFF,
        "patched_vulkan_assets": sorted(set(patched_used)),
        "android_target_patched": sorted(set(android_patched)),
        "obb_guid": obb_guid,
        "elapsed_sec": round(time.time() - t0, 2),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game_data_dir", type=Path, help="Path to original Schedule I_Data directory (read-only)")
    ap.add_argument("--patched-dir", type=Path, default=None, help="Directory with Vulkan-repacked .assets overrides")
    ap.add_argument("--out-dir", type=Path, required=True, help="Output directory for OBB(s)")
    ap.add_argument("--game-assembly", type=Path, default=None, help="Path to GameAssembly.dll to bundle inside single OBB")
    ap.add_argument("--package", default="com.schedule1.recomp")
    ap.add_argument("--version-code", type=int, default=1)
    ap.add_argument("--guid", default=DEFAULT_OBB_GUID)
    ap.add_argument("--single", action="store_true", help="Build 1 unified ZIP32 main OBB using UnityFS LZ4HC data.unity3d")
    ap.add_argument("--hc-level", type=int, default=9, help="LZ4HC compression level (default: 9)")
    ap.add_argument("--main-only", action="store_true")
    ap.add_argument("--patch-only", action="store_true")
    args = ap.parse_args()
    if args.single:
        res = build_single_obb(
            args.game_data_dir, args.patched_dir, args.out_dir,
            game_assembly_dll=args.game_assembly,
            package=args.package, version_code=args.version_code,
            obb_guid=args.guid, hc_level=args.hc_level,
        )
    else:
        res = build_split_obbs(
            args.game_data_dir, args.patched_dir, args.out_dir,
            args.package, args.version_code, args.guid,
            main_only=args.main_only,
            patch_only=args.patch_only,
        )
    print(json.dumps(res, indent=2))


if __name__ == "__main__":
    main()
