# Godot 4.8.0 with FSR 4, XeSS, DLSS and FSR frame generation

The official [Godot 4.8-stable](https://github.com/godotengine/godot/tree/4.8-stable) source with three extra 3D upscalers and frame generation:

- **AMD FSR 4**, through AMD's own Vulkan DLLs, on the AMD cards that AMD supports.
- **Intel XeSS**, through Intel's own DLL, meant for Intel, NVIDIA and AMD cards.
- **NVIDIA DLSS Super Resolution**, through NVIDIA's own DLL and a small bridge DLL, for GeForce RTX cards.
- **AMD FSR 3.1.6 frame generation**, through AMD's own Vulkan DLLs, not tied to a card brand. It shows a calculated
  picture between every two real ones.

It also fixes the position of SDFGI light under an orthographic camera.

This is an unofficial build. It is not made or endorsed by the Godot project, AMD, Intel or NVIDIA. Godot's own readme is in
[README-GODOT.md](README-GODOT.md).

## What was tested, and what wasn't

| | |
|---|---|
| FSR 4 | Runs on one PC with a Radeon RX 7900 XTX on Windows (FSR 4.1.2). No other card has run it. |
| XeSS | Runs on the same RX 7900 XTX. **No Intel or NVIDIA card has run it yet.** |
| DLSS | **No GeForce card has run it yet.** On the same RX 7900 XTX, OptiScaler took its inputs and ran FSR 4.1.2 with them. Also checked with a software Vulkan driver under Wine and a stand-in for the bridge DLL: picture direction, sizes, jitter, resize, 100%, resets, fallback. |
| Frame generation | **No real graphics card has run it yet.** Checked with a software Vulkan driver under Wine: picture order, resize, VSync, fullscreen, switching on and off. |
| SDFGI fix | Used on the same PC. |
| Builds | Only the Windows x86_64 editor, cross-compiled on Linux with MinGW. Export templates, MSVC and builds for other systems are untested. |

On that PC, one GPU-limited scene at 3440x1440 ran at 75 FPS native and 107 FPS with FSR 4 at 65% render scale.

GPU time of the upscaler itself, in milliseconds, on the RX 7900 XTX:

| Upscaler | 1080p, 65% scale | 1080p, 100% scale | 3440x1440, 65% scale | 3440x1440, 100% scale |
|---|---|---|---|---|
| FSR 4 (INT8) | 1.37 | 1.43 | 3.0 | 3.8 |
| XeSS | 0.72 | 0.78 | 1.53 | 1.71 |
| FSR 4 INT8-Lite* | 0.65 | 0.69 | 1.5 | 1.64 |

\* **Not part of this repository.** INT8-Lite was run through [OptiScaler](https://github.com/optiscaler/OptiScaler) with a
separate DLL. This build with AMD's files from the table below gives the FSR 4 (INT8) row.

These are single measurements on one card and say nothing about picture quality. Other cards will differ.

Reports from other cards are welcome. Please include the log lines that start with `FSR 4:`, `XeSS:`, `DLSS:` or `Frame generation:`.

## What you need

- Windows, the Vulkan driver and the Forward+ renderer. Direct3D 12, Mobile, Compatibility and VR views are not supported.
- For FSR 4: a Radeon RX 7000 or newer with driver 26.10.1 or newer.
- For DLSS: a GeForce RTX card.
- The vendor DLLs below, in the **same folder as the Godot program** (or the exported game). They are not in this
  repository.
- The [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist).

| For | Files | Where to get them |
|---|---|---|
| FSR 4 | `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll` | [FidelityFX SDK v2.4.0](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v2.4.0/Kits/FidelityFX/signedbin), folder `Kits/FidelityFX/signedbin` |
| Frame generation | `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_framegeneration_vk.dll` | The same AMD folder |
| XeSS | `libxess.dll` | [intel/xess at de0fb9c1c510](https://github.com/intel/xess/tree/de0fb9c1c510/bin), folder `bin` |
| DLSS | `nvngx_dlss.dll`, `dlss_bridge.dll` | The first from [NVIDIA/DLSS at 9981c6350dc5](https://github.com/NVIDIA/DLSS/tree/9981c6350dc58c0ce21f024fd65e31e851c31689/lib/Windows_x86_64/rel). The second has to be built: it wraps NVIDIA's link library behind the functions in `thirdparty/dlss_bridge/dlss_bridge.h`. `misc/dlss_bridge/build.sh <folder>` does that on Linux with clang, lld and MinGW, and fetches NVIDIA's files |

Each upscaler works without the other's files. If the files, the card or the driver don't fit, the engine still starts and
uses FSR 2 instead. The log says why.

## Using it

In the project settings, set **Rendering > Scaling 3D > Mode** to "FSR 4 (AMD Vulkan)" "XeSS (Vulkan)" or "DLSS (NVIDIA Vulkan)" and **Scale**
below 1.0. A scale of 1.0 uses the upscaler as anti-aliasing only. MSAA and TAA are switched off while either one runs.

From a script:

```gdscript
if RenderingServer.is_fsr4_available():
	get_viewport().scaling_3d_mode = Viewport.SCALING_3D_MODE_FSR4
elif RenderingServer.is_xess_available():
	get_viewport().scaling_3d_mode = Viewport.SCALING_3D_MODE_XESS
elif RenderingServer.is_dlss_available():
	get_viewport().scaling_3d_mode = Viewport.SCALING_3D_MODE_DLSS
get_viewport().scaling_3d_scale = 0.67
```

New in `RenderingServer`:

| Method | Meaning |
|---|---|
| `is_fsr4_available()`, `is_xess_available()`, `is_dlss_available()` | Whether the upscaler can run here |
| `get_fsr4_version()`, `get_xess_version()` | The version in use |
| `get_dlss_status()` | Why DLSS can't run, empty when it can |
| `get_upscaler_gpu_time()` | GPU milliseconds taken by FSR 2, FSR 4, XeSS or DLSS |
| `fsr4_reset_history()` | Call it after a camera cut or teleport. Works for FSR 4, XeSS and DLSS |

A project that names `SCALING_3D_MODE_FSR4`, `SCALING_3D_MODE_XESS` or `SCALING_3D_MODE_DLSS` in a script won't compile on the official Godot.

### Frame generation

```gdscript
if RenderingServer.is_frame_generation_available():
	RenderingServer.set_frame_generation_enabled(true)
else:
	print(RenderingServer.get_frame_generation_status())
```

Works in the main window with every upscaler choice, also with none. The interface is kept out of the calculated picture.

- AMD advises 60 real FPS or more. With VSync on, real FPS is held to half of the screen's refresh rate.
- The card's driver must offer separate queues for showing pictures and for waiting on the screen, and graphics memory
  that the processor can't see. Some integrated graphics lack one of these; frame generation then stays off.
- **Only one program at a time.** AMD's Vulkan DLL shares its signals with every other program that uses it, and two of
  them freeze each other. This build refuses to start it while another program has it. It can't stop another program from
  starting it later.
- Not supported: HDR output, 2D HDR, 2D MSAA, and a 3D view that doesn't fill the window.
- `rendering/frame_generation/debug_view`: 1 marks calculated pictures, 2 shows AMD's debug view, 3 shows only them.

### FSR 4 settings

Under `rendering/scaling_3d/`:

| Setting | Default | Meaning |
|---|---|---|
| `fsr4_sharpening` | 0 | 0 to 1, 0 is off |
| `fsr4_ortho_depth` | on | See below |
| `fsr4_ortho_depth_m` | 15 | Pretend distance to the lens, in metres |
| `fsr4_ortho_focus_m` | 70 | Distance from your camera to what it looks at. **Set this to match your own camera.** |
| `fsr4_version` | empty | Part of a version name, to pick another version from AMD's DLL |
| `fsr4_debug` | off | AMD's own checks and debug view |

FSR expects a perspective camera. The evenly spaced depth of an orthographic camera can make it miss ground that was
just uncovered, which shows as ghosting. With `fsr4_ortho_depth` on, FSR 4 gets a copy of the depth that is bent as if
seen through a lens. The picture itself doesn't change, and perspective cameras aren't affected.

## Building

On Linux, for Windows. The first build takes roughly an hour on 4 cores.

```
sudo apt-get install g++-mingw-w64-x86-64-posix
pip install scons zstandard
scons platform=windows arch=x86_64 target=editor production=yes lto=none use_mingw=yes \
	d3d12=no angle=no accesskit=no debug_symbols=no
```

The programs land in `bin/`. These options leave out Direct3D 12, ANGLE, screen reader support and link-time
optimisation. For other ways to build, see
[Godot's guide](https://docs.godotengine.org/en/stable/engine_details/development/compiling/index.html).

## What was changed

Each change is its own commit on top of the untouched Godot source, so `git log` and `git show` give the exact
differences:

1. Import of Godot 4.8-stable (`6b1d9928daae3867beddb1110a99468b4b09cf34`), without its `.github` folder.
2. Vulkan features and hooks that AMD's library needs, switched on for AMD cards only.
3. The FSR 4 scaling mode (`servers/rendering/renderer_rd/effects/fsr4.cpp`).
4. The XeSS scaling mode (`servers/rendering/renderer_rd/effects/xess.cpp`).
5. The SDFGI fix (`servers/rendering/renderer_rd/shaders/environment/gi.glsl`). The upscalers don't need it.
6. Frame generation (`drivers/vulkan/frame_generation_vulkan.cpp` and
   `servers/rendering/renderer_rd/effects/frame_generation.cpp`).
7. The DLSS scaling mode (`servers/rendering/renderer_rd/effects/dlss.cpp` and `drivers/vulkan/dlss_vulkan.cpp`).

For developers without a supported Radeon: with the environment variable `RPG_FSR_ANY_CARD` set and `fsr4_version` at
`3.1`, other cards can run the older FSR 3.1 from the same AMD DLL. That tests the integration, not FSR 4 itself.

## Licences

Godot and the changes here are under the [MIT licence](LICENSE.txt). Third-party parts are listed in
[COPYRIGHT.txt](COPYRIGHT.txt). The AMD and Intel headers in `thirdparty/` are under the MIT licence too.

The DLLs have their own licences. If you ship them with a game, read these first and include their texts:
[AMD's](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/Kits/FidelityFX/docs/license.md) and
[Intel's](https://github.com/intel/xess/blob/de0fb9c1c510/LICENSE.txt), with its `third-party-programs.txt`, and
[NVIDIA's](https://github.com/NVIDIA/DLSS/blob/9981c6350dc58c0ce21f024fd65e31e851c31689/LICENSE.txt), which also asks for NVIDIA's marks in the game.
None of NVIDIA's files are in this repository.

FSR, FidelityFX and Radeon are trademarks of AMD. XeSS is a trademark of Intel. DLSS and GeForce RTX are
trademarks of NVIDIA.
