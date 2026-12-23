"""S Pen features: report the pen when the device has a real stylus digitizer.

Notes and the S Pen SDK enable pen mode (pen-only drawing, hover, pen settings)
only on Samsung builds: Spen.hasPenFeature() needs the floating feature
SPEN_VERSION or the system feature com.sec.feature.spen_usp. The S Pen SDK's
platform wrapper is left alone (faking a Samsung platform would turn on Samsung
framework calls); instead every PackageManager.hasSystemFeature(String) call in
the app goes through snotes/PenDevice, which answers com.sec.feature.spen_usp
from the input devices (a non-virtual device with SOURCE_STYLUS, e.g. the
N8000's Wacom digitizer) and forwards every other feature to Android.
Call sites are found by signature, so new ones in later releases are covered.

DeviceUtils.isSpenModel() builds Spen without a Context (so it checks the
Samsung sysfs node /sys/class/sec/sec_epen) and then reads the floating feature
SPEN_VERSION through the app's own FloatingFeature wrapper. That wrapper's
getInt results pass through PenDevice.floatingInt, which reports version 1 for
SPEN_VERSION when a stylus is present and the platform has no value.
"""
import re

PEN_DEVICE = """.class public final Lsnotes/PenDevice;
.super Ljava/lang/Object;
.source "snotes"

# 0 = not probed, 1 = stylus present, 2 = none
.field private static sStylus:I

.method public static hasStylus()Z
    .locals 5
    sget v0, Lsnotes/PenDevice;->sStylus:I
    if-eqz v0, :probe
    const/4 v1, 0x1
    if-ne v0, v1, :no
    return v1
    :no
    const/4 v0, 0x0
    return v0
    :probe
    invoke-static {}, Landroid/view/InputDevice;->getDeviceIds()[I
    move-result-object v0
    array-length v1, v0
    const/4 v2, 0x0
    :loop
    if-ge v2, v1, :none
    aget v3, v0, v2
    invoke-static {v3}, Landroid/view/InputDevice;->getDevice(I)Landroid/view/InputDevice;
    move-result-object v3
    if-eqz v3, :next
    invoke-virtual {v3}, Landroid/view/InputDevice;->isVirtual()Z
    move-result v4
    if-nez v4, :next
    const/16 v4, 0x4002
    invoke-virtual {v3, v4}, Landroid/view/InputDevice;->supportsSource(I)Z
    move-result v4
    if-eqz v4, :next
    const/4 v0, 0x1
    sput v0, Lsnotes/PenDevice;->sStylus:I
    return v0
    :next
    add-int/lit8 v2, v2, 0x1
    goto :loop
    :none
    const/4 v0, 0x2
    sput v0, Lsnotes/PenDevice;->sStylus:I
    const/4 v0, 0x0
    return v0
.end method

.method public static floatingInt(Ljava/lang/String;I)I
    .locals 1
    if-gtz p1, :keep
    if-eqz p0, :keep
    const-string v0, "SEC_FLOATING_FEATURE_FRAMEWORK_CONFIG_SPEN_VERSION"
    invoke-virtual {v0, p0}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v0
    if-eqz v0, :keep
    invoke-static {}, Lsnotes/PenDevice;->hasStylus()Z
    move-result v0
    if-eqz v0, :keep
    const/4 v0, 0x1
    return v0
    :keep
    return p1
.end method

.method public static hasSystemFeature(Landroid/content/pm/PackageManager;Ljava/lang/String;)Z
    .locals 1
    if-eqz p1, :real
    const-string v0, "com.sec.feature.spen_usp"
    invoke-virtual {v0, p1}, Ljava/lang/String;->equals(Ljava/lang/Object;)Z
    move-result v0
    if-eqz v0, :real
    invoke-static {}, Lsnotes/PenDevice;->hasStylus()Z
    move-result v0
    return v0
    :real
    invoke-virtual {p0, p1}, Landroid/content/pm/PackageManager;->hasSystemFeature(Ljava/lang/String;)Z
    move-result v0
    return v0
.end method
"""

FLOATING = "Lcom/samsung/android/support/senl/nt/platform/framework/feature/FloatingFeature;"

CALL = re.compile(
    r"invoke-virtual(/range)? \{([^}]*)\}, Landroid/content/pm/PackageManager;->hasSystemFeature\(Ljava/lang/String;\)Z"
)
NEW = r"invoke-static\1 {\2}, Lsnotes/PenDevice;->hasSystemFeature(Landroid/content/pm/PackageManager;Ljava/lang/String;)Z"


def apply(t):
    shims = [p for d in t.smali_dirs() for p in [d / "snotes/SemShim.smali"] if p.exists()]
    if not shims:
        raise t.Error("snotes/SemShim.smali not found (patch 020 must run first)")
    out = shims[0].parent / "PenDevice.smali"

    n = files = 0
    spen = False
    for p in t.classes_with("Landroid/content/pm/PackageManager;->hasSystemFeature(Ljava/lang/String;)Z"):
        if p.parent.name == "snotes":
            continue
        text = t.read(p)
        new, k = CALL.subn(NEW, text)
        if k:
            t.write(p, new)
            n += k
            files += 1
            spen |= "com.sec.feature.spen_usp" in text
    if not spen:
        raise t.Error("no hasSystemFeature call next to com.sec.feature.spen_usp: pen check changed")
    t.write(out, PEN_DEVICE)

    ff = t.class_file(FLOATING)
    text = t.read(ff)
    for sig in ("getInt(Ljava/lang/String;)I", "getInt(Ljava/lang/String;I)I"):
        a, b = t.method_span(text, sig)
        body = text[a:b]
        if body.count("    move-result p0\n") != 1 or "    return p0\n" not in body:
            raise t.Error(f"FloatingFeature.{sig} changed shape")
        body = body.replace("    move-result p0\n", "    move-result p0\n"
                            "    invoke-static {p1, p0}, Lsnotes/PenDevice;->floatingInt(Ljava/lang/String;I)I\n"
                            "    move-result p0\n")
        text = text[:a] + body + text[b:]
    t.write(ff, text)
    print(f"       hasSystemFeature calls routed through snotes/PenDevice: {n} in {files} files")
