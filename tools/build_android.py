"""Build the APK (PICO and Samsung Galaxy XR / Android XR, one APK) without Gradle: CMake/Ninja (NDK) -> aapt2 -> zip -> zipalign -> apksigner.

    python tools/build_android.py                 # build build/android/sandbox.apk
    python tools/build_android.py --install       # + adb install
    python tools/build_android.py --run           # + install, launch and follow logcat
    python tools/build_android.py --serial emulator-5554 --run
    python tools/build_android.py --galaxy --run               # the Galaxy XR
With no --serial, --install and --run go to the PICO headset (the default target since 2026-11-18): a USB-connected
PICO first, then one on Wi-Fi. --galaxy picks the Galaxy XR instead.
    python tools/build_android.py --soundtest     # also pack the placeholder test sounds (assets/sound/test)
    python tools/build_android.py --playtest-copy --install   # "Heavenly Hollow Playtest" (net.warlok.sandboxxr.playtest):
                                                  # a separate app with its own saves, signed with this Mac's key
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import zipfile
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WINDOWS = os.name == "nt"
SDK = os.environ.get("ANDROID_SDK_ROOT") or os.environ.get("ANDROID_HOME")
if not SDK:
    SDK = os.path.join(os.environ["LOCALAPPDATA"], "Android", "Sdk") if WINDOWS else os.path.expanduser("~/Library/Android/sdk")
SUFFIX = ".exe" if WINDOWS else ""
NDK = sorted(glob.glob(os.path.join(SDK, "ndk", "*")))[-1]
CMAKE_BIN = sorted(glob.glob(os.path.join(SDK, "cmake", "*", "bin")))[-1]
BUILD_TOOLS = sorted(glob.glob(os.path.join(SDK, "build-tools", "*")))[-1]
PLATFORM = sorted(glob.glob(os.path.join(SDK, "platforms", "android-*")))[0]
ADB = os.path.join(SDK, "platform-tools", "adb" + SUFFIX)
JAVA_HOME = os.environ.get("JAVA_HOME") or (r"C:\Program Files\Android\Android Studio\jbr" if WINDOWS else "/Applications/Android Studio.app/Contents/jbr/Contents/Home")
PACKAGE = "net.warlok.sandboxxr"
ABI = "arm64-v8a"
# Compile jobs: ninja would start ~26 here, at up to 2.6 GB each (2026-11-16). SANDBOX_JOBS overrides.
JOBS = int(os.environ.get("SANDBOX_JOBS", "4"))


def run(cmd, **kw):
    print(">", " ".join(cmd) if isinstance(cmd, list) else cmd)
    r = subprocess.run(cmd, **kw)
    if r.returncode != 0:
        sys.exit(r.returncode)
    return r


def build_native(build_type):
    out = os.path.join(ROOT, "build", "android", "native")
    run([os.path.join(CMAKE_BIN, "cmake" + SUFFIX), "-G", "Ninja", "-S", ROOT, "-B", out,
         f"-DCMAKE_TOOLCHAIN_FILE={NDK}/build/cmake/android.toolchain.cmake",
         f"-DCMAKE_MAKE_PROGRAM={os.path.join(CMAKE_BIN, 'ninja' + SUFFIX)}",
         f"-DANDROID_ABI={ABI}", "-DANDROID_PLATFORM=android-29", f"-DCMAKE_BUILD_TYPE={build_type}"],
        stdout=subprocess.DEVNULL)
    run([os.path.join(CMAKE_BIN, "cmake" + SUFFIX), "--build", out, "--parallel", str(JOBS)])
    return os.path.join(out, "libsandbox.so")


def stage_assets(out, soundtest):
    """assets/ as it goes into the APK: everything but the placeholder test sounds, unless asked for."""
    stage = os.path.join(out, "assets")
    if os.path.exists(stage):
        shutil.rmtree(stage)
    test = os.path.normpath(os.path.join(ROOT, "assets", "sound", "test"))

    def skip(folder, names):
        return [n for n in names if not soundtest and os.path.normpath(os.path.join(folder, n)) == test]

    shutil.copytree(os.path.join(ROOT, "assets"), stage, ignore=skip)
    return stage


def package(lib, soundtest=False, keystore=None, package_id=None):
    out = os.path.join(ROOT, "build", "android")
    manifest = os.path.join(ROOT, "android", "AndroidManifest.xml")
    if package_id and package_id != PACKAGE:
        # The parallel playtest install: the same game under its own application ID and name, so it keeps its own saves
        # and can be signed with a different key than the original install.
        out = os.path.join(out, "playtest")
        os.makedirs(out, exist_ok=True)
        android = "http://schemas.android.com/apk/res/android"
        ET.register_namespace("android", android)
        tree = ET.parse(manifest)
        tree.getroot().set("package", package_id)
        tree.getroot().find("application").set(f"{{{android}}}label", "Heavenly Hollow Playtest")
        manifest = os.path.join(out, "AndroidManifest.xml")
        tree.write(manifest, encoding="utf-8", xml_declaration=True)
    assets = stage_assets(out, soundtest)
    base = os.path.join(out, "base.apk")
    res_zip = os.path.join(out, "res.zip")
    run([os.path.join(BUILD_TOOLS, "aapt2" + SUFFIX), "compile", "--dir", os.path.join(ROOT, "android", "res"), "-o", res_zip])
    run([os.path.join(BUILD_TOOLS, "aapt2" + SUFFIX), "link", "-o", base, res_zip,
         "--manifest", manifest,
         "-A", assets,   # creature files, sounds etc. (core/assets.h)
         "-I", os.path.join(PLATFORM, "android.jar"),
         "--min-sdk-version", "29", "--target-sdk-version", "32"])
    unaligned = os.path.join(out, "unaligned.apk")
    loader = os.path.join(ROOT, "third_party", "openxr", "lib", ABI, "libopenxr_loader.so")
    with zipfile.ZipFile(base) as zin, zipfile.ZipFile(unaligned, "w") as zout:
        for item in zin.infolist():
            zout.writestr(item, zin.read(item.filename))
        # Native libs stay uncompressed so they can be mapped straight from the APK.
        for so in (lib, loader):
            zout.write(so, f"lib/{ABI}/{os.path.basename(so)}", compress_type=zipfile.ZIP_STORED)
    aligned = os.path.join(out, "aligned.apk")
    run([os.path.join(BUILD_TOOLS, "zipalign" + SUFFIX), "-f", "-P", "16", "4", unaligned, aligned])
    apk = os.path.join(out, "sandbox.apk")
    env = dict(os.environ, JAVA_HOME=JAVA_HOME)
    keystore = os.path.expanduser(keystore or "~/.android/debug.keystore")
    signer = ["cmd", "/c", os.path.join(BUILD_TOOLS, "apksigner.bat")] if WINDOWS else [os.path.join(BUILD_TOOLS, "apksigner")]
    run(signer + ["sign", "--ks", keystore,
         "--ks-pass", "pass:android", "--key-pass", "pass:android", "--ks-key-alias", "androiddebugkey",
         "--out", apk, aligned], env=env)
    for f in (base, unaligned, aligned, res_zip):
        os.remove(f)
    if os.path.exists(apk + ".idsig"):
        os.remove(apk + ".idsig")
    print(f"APK: {apk} ({os.path.getsize(apk) / 1024:.0f} KB)")
    return apk


def is_pico(serial):
    """Whether this device's system says PICO made it. Never an emulator: name one with --serial."""
    if serial.startswith("emulator-"):
        return False
    out = subprocess.run([ADB, "-s", serial, "shell", "getprop ro.product.manufacturer; getprop ro.product.brand"],
                         capture_output=True, text=True).stdout
    return "pico" in out.lower()


def pick_device(galaxy=False):
    """The serial to install to: a PICO by default (USB before Wi-Fi), or the Galaxy XR with galaxy=True."""
    out = subprocess.run([ADB, "devices", "-l"], capture_output=True, text=True).stdout.splitlines()[1:]
    devs = [l.split() for l in out if " device " in f" {l} "]
    hits = [d[0] for d in devs if ("xrvst2" in " ".join(d) if galaxy else is_pico(d[0]))]   # xrvst2: the Galaxy XR
    hits.sort(key=lambda s: ":" in s)   # USB serials before ip:port
    if not hits:
        sys.exit(f"no {'Galaxy XR' if galaxy else 'PICO'} headset connected (adb devices: {[d[0] for d in devs]}); "
                 f"pass --serial to choose one")
    return hits[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", action="store_true")
    ap.add_argument("--run", action="store_true")
    ap.add_argument("--serial", help="install to this device (default: the PICO)")
    ap.add_argument("--galaxy", action="store_true", help="install to the Galaxy XR instead of the PICO")
    ap.add_argument("--keystore", help="original Android debug signing key for an in-place update")
    ap.add_argument("--debug", action="store_true", help="RelWithDebInfo native build")
    ap.add_argument("--soundtest", action="store_true", help="pack assets/sound/test (play it with debug.sandbox.soundtest 1)")
    ap.add_argument("--playtest-copy", action="store_true", help="build Heavenly Hollow Playtest (" + PACKAGE + ".playtest), "
                    "a parallel install with its own saves")
    args = ap.parse_args()
    lib = build_native("RelWithDebInfo" if args.debug else "Release")
    package_id = PACKAGE + ".playtest" if args.playtest_copy else PACKAGE
    apk = package(lib, args.soundtest, args.keystore, package_id)
    if args.install or args.run:
        serial = args.serial or pick_device(args.galaxy)
        print(f"device: {serial}")
        adb = [ADB, "-s", serial]
        run(adb + ["install", "-r", apk])
        # PICO asks for hand tracking with a dialog that takes focus and stops the session; grant it up front.
        subprocess.run(adb + ["shell", "pm", "grant", package_id, "com.picovr.permission.HAND_TRACKING"], capture_output=True)
        if args.run:
            subprocess.run(adb + ["shell", "am", "force-stop", package_id])
            subprocess.run(adb + ["logcat", "-c"])
            run(adb + ["shell", "am", "start", "-n", f"{package_id}/android.app.NativeActivity"])
            subprocess.run(adb + ["logcat", "-s", "Sandbox:V", "OpenXR-Loader:V", "AndroidRuntime:E", "DEBUG:V"])


if __name__ == "__main__":
    main()
