#!/bin/sh
# Dev only: rebuild the GL shim and replace it inside the installed app (needs adb root).
# Release builds still go through tools/snotes.py all + install.
set -e
cd "$(dirname "$0")/../glshim"
./build.sh
PKG=com.samsung.android.app.notes
D=$(adb shell pm path $PKG | sed 's/package://; s#/base.apk##' | tr -d '\r')
for f in libsnshim.so libSNE.so; do
    adb push out/$f /data/local/tmp/$f >/dev/null
    adb shell "cp /data/local/tmp/$f $D/lib/arm/$f && chown system:system $D/lib/arm/$f && chmod 755 $D/lib/arm/$f && restorecon $D/lib/arm/$f && rm /data/local/tmp/$f"
done
adb shell am force-stop $PKG
echo "swapped into $D"
