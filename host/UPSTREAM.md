# Dream Pro playback ports

Lumi by bilili-syy, commit `e27a6a748712b29080c1e0f44de3448d85429536`, GPL-3.0. The GLSL in `cinema_ambient.h` ports the four directional bands, inward taps, along-edge filter, temporal blend, luminance limiting and near/far halo composition from `UnityProject/Assets/Shaders/AmbientKawaseBlur.shader` and `AmbientEdgeGlow.shader`. The GPU pass order and timing in `browser_xr.cpp` follow `Scripts/Rendering/AmbientLightSampler.cs` and `Scripts/Core/AmbientColorMath.cs`. The desktop and headset use the existing flattened Flutter producer and GLES renderer. The Unity material system, glass blur and independent MR wash dome are outside this port.

ABPlayer by qy4747, commit `89f6a5a1a52b8b46234de92f71fadd09d564d28d`, GPL-3.0. The implementation was reviewed against `quest-apk/Assets/Shaders/SpatialVideo.shader`, `quest-apk/Assets/ABPlayer/Scripts/StereoAspect.cs`, `BilibiliClient.Playback.cs`, and `Danmaku/DanmakuController.cs` and `DanmakuMeshRenderer.cs` beneath the scripts directory. Dream Pro implements the corresponding eye rectangles for the existing OpenXR/SXR stereo submission and puts the PiliPlus danmaku feed on a full, viewer-centered cylinder. The renderer also follows the equirectangular heading and elevation used by Lumi's `SpatialVideoPanorama.shader` and `SpatialVideoSampling.hlsl`.

Upstream repositories

- https://github.com/bilili-syy/Lumi
- https://github.com/qy4747/abplayer-monorepo

The GPL version 3 text is in `GPL-3.0.txt`.
