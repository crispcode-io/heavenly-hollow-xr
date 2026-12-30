# Heavenly Hollow

*A little haunted. A little home.*

![Heavenly Hollow](docs/images/poster.jpg)

A mixed-reality garden that sits on your real table. Dig, water and plant with your bare hands or with controllers,
and little spirits called Nuvlets come to visit, settle in and become your friends. Cozy and a little spooky, never
scary. In English and Simplified Chinese.

- **Garden with your hands.** Soil, sand and water behave like the real thing: a hollow fills to make a pond, wet soil
  darkens, and sown grass creeps across damp ground.
- **Meet 92 Nuvlets.** Each one wants different plants, food and a home. Make it happy and it moves in, and a paper
  lantern lights beside its bed.
- **Follow Kuro.** A black cat talks you through each step. You can turn his narration off in the settings.
- **Your room, or ours.** Play in your own room with passthrough, or in the cozy workroom behind Lantern Games.

## Install

Download the APK from this repository's **Releases** page and install it on an OpenXR headset that runs Android:

```bash
adb install -r <the downloaded file>.apk
```

## Build

The game is C++20 on OpenXR and OpenGL ES 3, with no engine, no Java code and no Gradle. You need Python 3 and, from
Android Studio, the Android SDK, NDK r28 and CMake.

```bash
python3 tools/build_android.py
```

This writes `build/android/sandbox.apk`, signed with your own Android debug key. Add `--install` to put it on a
connected headset, and `--serial <id>` to choose which one.

An APK you build yourself has a different signature from the one on the Releases page, so uninstall one before
installing the other. Uninstalling deletes your saved gardens.

## What is where

| Folder | What |
|---|---|
| `src/sim` | the sand, soil and water simulation |
| `src/game` | the garden, tools, Nuvlets, levels, menus and Kuro |
| `src/render` | the renderer and its shaders |
| `src/core` | maths, threads and sound |
| `src/platform` | the headset app, the desktop preview and a benchmark |
| `assets` | models, sound, voice and text the game loads |
| `android` | the manifest and launcher icons |
| `third_party` | OpenXR, OpenGL ES headers and stb_vorbis |

## Licence

Copyright (c) 2026 Justin Crisp (Warlok Entertainment). All rights reserved. The code is here to be read, not reused:
see [LICENSE](LICENSE). Third-party parts keep their own licences: see [THIRD_PARTY.md](THIRD_PARTY.md).
