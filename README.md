# Longpipe Background Removal for OBS

An OBS Studio filter that removes the background behind a person on camera, using the
[Longpipe](https://longpipe.dev) matting model. It gives a clean, Zoom-like cutout with soft
hair edges, works in dim rooms, and runs on ordinary laptops.

> Not affiliated with or endorsed by Longpipe. This plugin uses Longpipe's openly licensed
> (MIT) ONNX model files.

## Install (Windows)

1. Close OBS.
2. Download the latest `obs-longpipe-background-…-windows-x64-installer.exe` from
   [Releases](https://github.com/rsm-faculty/obs-longpipe-background/releases) and run it.
3. Open OBS, right-click your camera source, choose **Filters**, click **+** and add
   **Background Removal (Longpipe)**.

The camera now has a see-through background, so anything placed below it in the scene
(an image, a colour, a video) shows behind you.

Needs OBS Studio 30 or later, 64-bit Windows 10 or 11.

## Updates

On Windows, the plugin checks GitHub for a newer release each time OBS opens. If there is one, it asks:
**Update now** (downloads the installer, closes OBS, installs, opens OBS again), **Remind me next time**,
or **Skip this version**. Nothing is sent except a normal request for the latest release.

## Settings

| Setting | What it does |
| --- | --- |
| Quality | **Automatic** starts with the best model and steps down if the computer can't keep up. Or pick Best / Balanced / Fast. |
| Use the graphics chip | Runs the model on the graphics chip through DirectML (any DirectX 12 GPU). Falls back to the processor. |
| Keep the cutout in step | On by default. Each mask is laid over the exact camera picture it was made from, so the cutout never trails behind you. Costs a frame or two of delay. |
| Steadiness | Higher values reduce flicker on still areas; moving areas always follow straight away. |
| Edge sharpness | Higher values give crisper, less see-through edges. |
| Brighten me | Lifts dark tones, for dim rooms. |
| Status | Which model is running, where, and how long each frame takes. |

For scripts and tools: the filter kind is `longpipe_background_filter`, with settings
`quality` (0 auto, 1 best, 2 balanced, 3 fast), `use_gpu`, `in_step`, `smoothness` (0 to 100),
`sharpness` (0.5 to 4) and `brighten` (0 to 100). It can be added with obs-websocket's
`CreateSourceFilter`.

## How it works

Each frame, the camera picture is scaled down on the graphics chip to the model's size
(640x400, 512x320 or 384x224), read back without stalling, and run through ONNX Runtime on a
background thread. The mask is smoothed over time (motion-aware), uploaded as a texture and
enlarged with a colour-aware filter so edges follow hair and shoulders. OBS never waits for the
model: it always draws with the newest mask.

## Build

Windows builds run on GitHub Actions (`.github/workflows/build.yaml`), producing a zip and an
installer. Locally on Linux:

```sh
sudo apt install libobs-dev cmake ninja-build
cmake --preset ubuntu-x86_64
cmake --build build_x86_64
```

CMake downloads ONNX Runtime (and DirectML on Windows) and the Longpipe models, checking each
file's SHA-256.

## Licences

- This plugin: GPL-2.0-or-later (see `LICENSE`). Based on the official
  [OBS plugin template](https://github.com/obsproject/obs-plugintemplate).
- Longpipe models: MIT, Copyright (c) 2026 Sam Bhattacharyya (`data/licenses/Longpipe-LICENSE.txt`).
- ONNX Runtime: MIT, Microsoft. DirectML: Microsoft DirectML licence. Both licence files are
  installed with the plugin.
