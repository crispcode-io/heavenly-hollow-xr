cmake_minimum_required(VERSION 3.22)
project(sandbox_xr C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(AUDIO_SOURCES
  src/core/audio.cpp
  src/core/sound_bank.cpp
  src/core/sound_mixer.cpp
  src/core/vorbis.c
)
# stb_vorbis is third-party code: build it quietly.
if(MSVC)
  set_source_files_properties(src/core/vorbis.c PROPERTIES COMPILE_OPTIONS "/w")
else()
  set_source_files_properties(src/core/vorbis.c PROPERTIES COMPILE_OPTIONS "-w")
endif()

set(COMMON_SOURCES
  ${AUDIO_SOURCES}
  src/core/jobs.cpp
  src/sim/sandsim.cpp
  src/sim/particles.cpp
  src/sim/terrain.cpp
  src/game/game.cpp
  src/game/garden_walk.cpp
  src/platform/desktop/mac_garden_input.cpp   # the pointer tool set: the Mac cultivator's, and a headset visit's
  src/platform/desktop/mac_garden_view.cpp
  src/game/garden_lanterns.cpp
  src/game/game_sound.cpp
  src/game/demo.cpp
  src/game/world.cpp
  src/game/obstacles.cpp
  src/game/creatures.cpp
  src/game/creature_asset.cpp
  src/game/plant_rig.cpp
  src/game/ui.cpp
  src/game/director.cpp
  src/game/game_director.cpp
  src/game/game_kit.cpp
  src/game/progress.cpp
  src/game/tutorial.cpp
  src/game/text.cpp
  src/game/hands.cpp
  src/game/thumb_gesture.cpp
  src/game/hand_filter.cpp
  src/game/visitors.cpp
  src/game/species.cpp
  src/game/meshes.cpp
  src/game/main_menu.cpp
  src/game/creature_note.cpp
  src/game/game_room.cpp
  src/game/game_kuro.cpp
  src/game/game_kuro_body.cpp
  src/render/renderer.cpp
  src/render/renderer_menu.cpp
  src/render/renderer_note.cpp
  src/render/renderer_room.cpp
)
# Everything but the renderer: what the headless benchmark (tools/sim_bench.py) is built from.
set(SIM_SOURCES ${COMMON_SOURCES})
list(REMOVE_ITEM SIM_SOURCES src/render/renderer.cpp src/render/renderer_menu.cpp src/render/renderer_note.cpp src/render/renderer_room.cpp)

if(ANDROID)
  # Headset build: NativeActivity + OpenXR + GLES 3, no Java code at all.
  add_library(native_app_glue STATIC ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
  target_include_directories(native_app_glue PUBLIC ${ANDROID_NDK}/sources/android/native_app_glue)

  add_library(openxr_loader SHARED IMPORTED)
  set_target_properties(openxr_loader PROPERTIES
    IMPORTED_LOCATION ${CMAKE_SOURCE_DIR}/third_party/openxr/lib/${ANDROID_ABI}/libopenxr_loader.so)

  add_library(sandbox SHARED ${COMMON_SOURCES} src/platform/android/main_android.cpp)
  target_include_directories(sandbox PRIVATE src third_party third_party/openxr/include)
  target_compile_definitions(sandbox PRIVATE XR_USE_PLATFORM_ANDROID XR_USE_GRAPHICS_API_OPENGL_ES)
  target_compile_options(sandbox PRIVATE -O3 -fno-math-errno -fno-trapping-math -ffp-contract=fast
                         -Wall -Wno-unused-parameter -Wno-missing-field-initializers)
  target_link_options(sandbox PRIVATE -u ANativeActivity_onCreate -Wl,-z,max-page-size=16384 -Wl,--gc-sections -s)
  target_link_libraries(sandbox native_app_glue openxr_loader android log EGL GLESv3 aaudio)

  # Simulation benchmark, run from `adb shell` (no headset session needed).
  add_executable(sandbox_bench ${SIM_SOURCES} src/platform/bench/main_bench.cpp)
  target_include_directories(sandbox_bench PRIVATE src third_party)
  target_compile_options(sandbox_bench PRIVATE -O3 -fno-math-errno -fno-trapping-math -ffp-contract=fast)
  target_link_libraries(sandbox_bench log aaudio)
elseif(APPLE)
  enable_language(OBJCXX)
  # Desktop preview (macOS, clang): the same sim, game and renderer in a GLFW window on GL 4.1 core, with live sound
  # through CoreAudio. Build into build/mac (MAC.md). The test files are globbed so one added to the Windows list
  # below builds here too; sandbox_soundtest is Win32 only.
  find_package(glfw3 3.3 REQUIRED)
  file(GLOB DESKTOP_TESTS CONFIGURE_DEPENDS src/platform/desktop/*_test.cpp)
  set(MAC_FLAGS -O3 -fno-math-errno -fno-trapping-math -ffp-contract=fast
                -Wall -Wno-unused-parameter -Wno-missing-field-initializers)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64")
    list(APPEND MAC_FLAGS -mavx2 -mfma)   # an Intel Mac; Apple Silicon takes the NEON path in core/simd.h
  endif()
  add_executable(sandbox_desktop ${COMMON_SOURCES} src/platform/desktop/garden_walk_check.cpp src/platform/desktop/main_desktop.cpp src/platform/desktop/glload_mac.cpp
                 src/platform/desktop/text_check.cpp src/platform/desktop/film.cpp
                 src/platform/desktop/mac_garden_session.cpp src/platform/desktop/mac_gamepad.cpp
                 src/platform/desktop/mac_journal.cpp src/platform/desktop/mac_controls_check.cpp
                 src/platform/desktop/mac_garden_hud.mm src/platform/desktop/mac_journal_panel.mm ${DESKTOP_TESTS})
  set_target_properties(sandbox_desktop PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  set_source_files_properties(src/platform/desktop/mac_garden_hud.mm src/platform/desktop/mac_journal_panel.mm
                              PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_include_directories(sandbox_desktop PRIVATE src third_party third_party/gles)
  target_compile_options(sandbox_desktop PRIVATE ${MAC_FLAGS})
  target_compile_definitions(sandbox_desktop PRIVATE GL_SILENCE_DEPRECATION GLFW_INCLUDE_NONE)
  target_link_libraries(sandbox_desktop glfw "-framework OpenGL" "-framework Cocoa" "-framework IOKit"
                        "-framework AudioToolbox" "-framework CoreAudio")

  add_executable(sandbox_bench ${SIM_SOURCES} src/platform/bench/main_bench.cpp)
  target_include_directories(sandbox_bench PRIVATE src third_party)
  target_compile_options(sandbox_bench PRIVATE ${MAC_FLAGS})
  target_link_libraries(sandbox_bench "-framework AudioToolbox" "-framework CoreAudio")
else()
  # Desktop preview (Windows, MSVC): same sim, game and renderer on desktop GL 3.3.
  add_executable(sandbox_desktop ${COMMON_SOURCES} src/platform/desktop/garden_walk_check.cpp src/platform/desktop/thumb_gesture_test.cpp src/platform/desktop/main_desktop.cpp src/platform/desktop/glload.cpp
                 src/platform/desktop/text_check.cpp src/platform/desktop/turn_test.cpp src/platform/desktop/finale_test.cpp src/platform/desktop/welcome_test.cpp
        src/platform/desktop/levels_test.cpp
                 src/platform/desktop/settings_test.cpp src/platform/desktop/hand_test.cpp
                 src/platform/desktop/props_test.cpp src/platform/desktop/ground_test.cpp
                 src/platform/desktop/seed_test.cpp src/platform/desktop/acts_test.cpp
                 src/platform/desktop/menu_test.cpp src/platform/desktop/cnote_test.cpp
                 src/platform/desktop/fan_test.cpp src/platform/desktop/room_test.cpp src/platform/desktop/kurotalk_test.cpp src/platform/desktop/kurobody_test.cpp src/platform/desktop/film.cpp
                 src/platform/desktop/grip_test.cpp)
  target_include_directories(sandbox_desktop PRIVATE src third_party third_party/gles)
  if(MSVC)
    target_compile_options(sandbox_desktop PRIVATE /O2 /fp:fast /W3 /wd4244 /wd4305 /wd4267 /arch:AVX2 /utf-8)
    target_compile_definitions(sandbox_desktop PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  target_link_libraries(sandbox_desktop opengl32 gdi32 user32)
  # The director test is added here, apart from the list above, so branches that add their own test files there merge cleanly.
  target_sources(sandbox_desktop PRIVATE src/platform/desktop/director_test.cpp)
  target_sources(sandbox_desktop PRIVATE src/platform/desktop/firstten_test.cpp)   # "--script firstten": the First Lantern
  # "--script kuropet": petting Kuro. The Mac build globs *_test.cpp; this list is by hand, and main_desktop.cpp calls it.
  target_sources(sandbox_desktop PRIVATE src/platform/desktop/kuropet_test.cpp)

  add_executable(sandbox_bench ${SIM_SOURCES} src/platform/bench/main_bench.cpp)
  target_include_directories(sandbox_bench PRIVATE src third_party)
  if(MSVC)
    target_compile_options(sandbox_bench PRIVATE /O2 /fp:fast /W3 /wd4244 /wd4305 /wd4267 /arch:AVX2 /utf-8)
    target_compile_definitions(sandbox_bench PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()

  # Offline sound render: a scripted session through the mixer alone, written to a WAV (tools/sound_test.py).
  add_executable(sandbox_soundtest ${AUDIO_SOURCES} src/platform/desktop/main_soundtest.cpp)
  target_include_directories(sandbox_soundtest PRIVATE src third_party)
  if(MSVC)
    target_compile_options(sandbox_soundtest PRIVATE /O2 /fp:fast /W3 /wd4244 /wd4305 /wd4267 /arch:AVX2 /utf-8)
    target_compile_definitions(sandbox_soundtest PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
endif()
