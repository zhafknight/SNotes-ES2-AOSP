# SNotes ES2+AOSP

Patches that make **Samsung Notes** run on non-Samsung Android: AOSP and LineageOS
ROMs, including old 32-bit tablets whose GPU only has **OpenGL ES 2.0**.

This repository holds no Samsung code. You bring the Samsung Notes APK; the
scripts here decode it, apply the patches, and build an APK signed with your own key.

## What works

Tested on a Samsung GT-N8000 (Galaxy Note 10.1, 2012) running LineageOS
(Android 17, LineageOS 24, armeabi-v7a, Mali-400 with Mesa lima, GLES 2.0) with Samsung Notes 4.4.51.7.

- Notes, folders, text, images, PDFs
- Handwriting drawn on the GPU: all pens, highlighter, eraser (no software rendering)
- S Pen tools, pressure and pen-only mode, using the standard Android stylus events
- S Pen Quick tools: hover the pen over a note and press the Pen button
- Voice recording
- Samsung account sign-in (Samsung's own page, inside Notes) and Samsung Cloud sync,
  including auto sync. No Samsung Account app needed.

Not supported: shared notebooks and co-editing, instant push of changes from other
devices (the tablet syncs when Notes opens, after edits, or on *Sync now*).

## Patches

| Patch | What it does |
|---|---|
| `010_manifest_install` | Makes Samsung-only manifest requirements optional so the APK installs |
| `020_sem_framework` | Supplies Samsung framework APIs (`sem*`) that AOSP lacks |
| `030_spen_gles2` | Builds `glshim/`, a translation layer from GLES 3.0 / GLSL ES 3.00 to GLES 2.0 / ESSL 1.00, and points the S Pen engine at it |
| `040_spen_feature` | Reports the stylus digitizer as an S Pen |
| `050_voice_recorder` | Fixes the non-Samsung recorder path, which recursed until it crashed |
| `060_web_signin` | Finishes Notes' built-in web sign-in and serves its tokens in-process (`javasrc/`) |
| `070_spen_quick_tools` | Turns on S Pen Quick tools (hover + Pen button), hidden behind a One UI version check |

Patches find code by log strings, method signatures and class shapes, never by line
numbers or obfuscated names, so they are meant to keep applying to newer Notes
releases. A patch that no longer matches stops the build and names itself.

## Setup

Needs Linux (x86-64), a JDK 17+, `python3`, `zip`, `unzip`, `curl`, and `adb` to install.

```bash
git clone https://github.com/zhafknight/SNotes-ES2-AOSP.git
cd SNotes-ES2-AOSP
./setup.sh
```

`setup.sh` downloads Apktool and, unless your `ANDROID_HOME` already has them,
the Android SDK build-tools, a platform and the NDK into `.deps/` (Google's
sdkmanager asks you to accept its licences). It also makes your signing key in
`keys/`. Check what it found at any time with `python3 tools/snotes.py doctor`.

**Back up `keys/`.** Android only updates an app signed with the same key; a new
key means uninstalling Notes first.

## Build and install

1. Get the Samsung Notes APK that includes `armeabi-v7a` libraries and put it in `orig/`.
2. Build:
   ```bash
   python3 tools/snotes.py all orig/<notes>.apk
   ```
3. Connect the device with USB debugging and install:
   ```bash
   python3 tools/snotes.py install out/notes-<version>-es2.apk
   ```
   The install pushes in 16 MB pieces (some old USB stacks drop long transfers),
   checks the hash, installs with all permissions granted, and runs Android's code
   verifier over the patched classes.

If Samsung's own Notes is installed, uninstall it first: the signatures differ.

## Signing in

Open Notes → Settings → the Samsung account sync entry → sign in on Samsung's page.
Your password goes only to Samsung. The tokens Samsung returns are stored inside
Notes, encrypted with an Android Keystore key, and never logged.

## Updating to a new Notes version

Put the new APK in `orig/` and run the same two commands. If a patch reports
`[FAIL]`, Samsung changed that code; the patch's docstring explains what it looks for.

## Developer notes

- `glshim/build.sh tests` also builds `sntest` and `snvary`, on-device checks for the
  shader translator.
- `tools/hotswap.sh` rebuilds the shim and swaps it into the installed app (needs root adb).
- Tool paths can be overridden with `ANDROID_HOME`, `ANDROID_NDK_HOME`,
  `SNOTES_BUILD_TOOLS`, `SNOTES_ANDROID_JAR`, `SNOTES_D8_JAR`, `SNOTES_APKTOOL`,
  or `SNOTES_CLANG` + `SNOTES_SYSROOT` + `SNOTES_BUILTINS` for the shim.

## Licence and legal

The code in this repository is released under the [MIT licence](LICENSE). It covers
only this project's own files, not Samsung Notes.

Not affiliated with or endorsed by Samsung. Samsung, Galaxy and Samsung Notes are
trademarks of Samsung Electronics. This project distributes only its own patch
scripts and source code; do not upload Samsung's APK or builds made from it.
Samsung's servers decide whether they accept sign-in and sync from your device.
