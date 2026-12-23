"""S Pen Quick tools: hover the pen over a note and press the Pen button.

Samsung's Quick tools (the floating pen/colour/size dial) is driven by plain
Android events: the editor checks MotionEvent.isButtonPressed(BUTTON_STYLUS_PRIMARY)
on hover enter/move/exit, which the N8000's Wacom driver already sends (BTN_STYLUS).

Notes only allows it when a feature flag is set AND the device is a tablet AND
it has an S Pen. The flag is computed from the One UI version
(ro.build.version.oneui), which AOSP/LineageOS doesn't have, so it is always
false here. The tablet and S Pen checks stay (patch 040 makes the S Pen check
true when a real stylus digitizer exists); only the One UI flag is dropped.

The gate is found by shape, not by name: a boolean field test followed by
DeviceUtils.isTabletModel() and DeviceUtils.isSpenModel().
"""
import re

DEVICE_UTILS = "Lcom/samsung/android/support/senl/nt/base/common/util/DeviceUtils;"

GATE = re.compile(
    r"(    iget-boolean (v\d+), [vp]\d+, L[^;]+;->\w+:Z\n(?:\s*\.line \d+\n|\s*\n)*)"
    r"    if-eqz \2, (:cond_\w+)\n"
    r"((?:(?!\.end method)[^\n]*\n){0,12}?"
    r"    invoke-static \{\}, " + re.escape(DEVICE_UTILS) + r"->isTabletModel\(\)Z\n"
    r"(?:(?!\.end method)[^\n]*\n){0,12}?"
    r"    invoke-static \{\}, " + re.escape(DEVICE_UTILS) + r"->isSpenModel\(\)Z\n)"
)


def apply(t):
    hits = []
    for p in t.classes_with(DEVICE_UTILS + "->isSpenModel()Z"):
        text = t.read(p)
        new, k = GATE.subn(r"\1\4", text)
        if k:
            hits.append((p, new, k))
    total = sum(k for _, _, k in hits)
    if total != 1:
        raise t.Error(f"Quick tools gate: expected 1 match, found {total}: feature check changed")
    p, new, _ = hits[0]
    t.write(p, new)
    print(f"       Quick tools One UI check removed in {p.name}")
