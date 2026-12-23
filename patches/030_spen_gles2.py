"""S Pen renderer: run the GLES 3.0 engine on the GLES 2.0 Mali-400 (Mesa lima).

Builds glshim/ (libsnshim.so: GLES3 API and GLSL ES 3.00 -> GLES2/ESSL 1.00,
libSNE.so: EGL ES3 -> ES2 config/context), ships both in lib/armeabi-v7a and
retargets the renderer's DT_NEEDED entries in .dynstr only:
libGLESv3.so -> libsnshim.so, libEGL.so -> libSNE.so (same lengths).
Every library that imports GL/EGL is retargeted, so new renderer libraries in
later releases are covered.
"""
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import snotes  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
RENAMES = {b"libGLESv3.so": b"libsnshim.so", b"libGLESv2.so": b"libsnshim.so", b"libEGL.so": b"libSNE.so"}
OWN = {"libsnshim.so", "libSNE.so"}


def dynstr_range(data):
    if data[:4] != b"\x7fELF" or data[4] != 1:
        return None
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x2E)
    def sh(i):
        return struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize)
    names_off = sh(shstrndx)[4]
    for i in range(shnum):
        name, typ, _, _, off, size, *_ = sh(i)
        end = data.index(b"\0", names_off + name)
        if data[names_off + name:end] == b".dynstr":
            return off, size
    return None


def needed(path):
    out = subprocess.run(["readelf", "-d", str(path)], capture_output=True, text=True).stdout
    return [l.split("[")[1].split("]")[0] for l in out.splitlines() if "(NEEDED)" in l]


def retarget(path):
    data = bytearray(path.read_bytes())
    rng = dynstr_range(data)
    if not rng:
        return False
    off, size = rng
    seg = bytes(data[off:off + size])
    changed = False
    for old, new in RENAMES.items():
        assert len(old) == len(new)
        key = b"\0" + old + b"\0"
        i = seg.find(key)
        if i >= 0 and old.decode() in needed(path):
            data[off + i + 1:off + i + 1 + len(old)] = new
            seg = bytes(data[off:off + size])
            changed = True
    if changed:
        path.write_bytes(bytes(data))
    return changed


def apply(t):
    lib = t.root / "lib" / "armeabi-v7a"
    if not lib.is_dir():
        raise t.Error("no armeabi-v7a libraries")
    out = ROOT / "glshim" / "out"
    r = subprocess.run([str(ROOT / "glshim" / "build.sh")], capture_output=True, text=True,
                       env={**snotes.glshim_env(), "OUT": str(out)})
    if r.returncode:
        raise t.Error("glshim build failed:\n" + r.stdout + r.stderr)
    for so in OWN:
        shutil.copy2(out / so, lib / so)
    done = []
    for so in sorted(lib.glob("*.so")):
        if so.name in OWN:
            continue
        if retarget(so):
            done.append(so.name)
    if "libSPenSamsungNoteBundle.so" not in done:
        raise t.Error("renderer GL imports not found in libSPenSamsungNoteBundle.so")
    for so in done:
        left = [n for n in needed(lib / so) if n in ("libGLESv3.so", "libGLESv2.so", "libEGL.so")]
        if left:
            raise t.Error(f"{so} still needs {left}")
    print(f"       retargeted: {', '.join(done)}")
