# Third-party code

| Folder | What | Source | License |
|---|---|---|---|
| `openxr/include/openxr` | OpenXR 1.1.46 headers | Khronos OpenXR-SDK (copied from the UE 5.8 install, `Engine/Source/ThirdParty/OpenXR`) | Apache-2.0 |
| `openxr/lib/arm64-v8a/libopenxr_loader.so` | Khronos OpenXR loader for Android (runtime-broker aware) | Khronos OpenXR-SDK, same UE 5.8 copy | Apache-2.0 |
| `gles` | `GLES3/gl32.h`, `gl3platform.h`, `KHR/khrplatform.h` | Khronos headers from NDK r28 | MIT (Khronos) |
| `stb/stb_vorbis.c` | OGG Vorbis decoder v1.24 (compiled once in `src/core/vorbis.c`) | github.com/nothings/stb, downloaded 2026-11-12 with Justin's OK | public domain (or MIT) |

The desktop preview reuses the GLES 3.2 headers with `GL_GLES_PROTOTYPES=0`, so it gets the same
function-pointer types and constants and loads the functions from the desktop GL driver.
