#!/usr/bin/env python3
"""SNotes ES2+AOSP: Samsung Notes for non-Samsung AOSP/LineageOS devices (armeabi-v7a, GLES 2.0).

  snotes.py all <apk>       decode, patch, build, sign
  snotes.py decode <apk>    apktool decode into work/<version>
  snotes.py patch <dir>     apply patches/*.py in order
  snotes.py build <dir>     rebuild, zipalign, sign into out/
  snotes.py install <apk>   adb install -r (chunked push) and ART verify
  snotes.py doctor          show which build tools were found

Patches locate code by class descriptor, method signature or string
anchors, never by line number, so they survive dex reshuffles between
releases. A patch that no longer matches fails loudly with its id.
"""
import importlib.util
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEPS = ROOT / ".deps"
ABI_KEEP = {"armeabi-v7a"}


def _env_path(name):
    v = os.environ.get(name)
    return Path(v).expanduser() if v else None


def _newest(d):
    """Newest versioned subdirectory of d (e.g. build-tools/35.0.0), or None."""
    if not d or not d.is_dir():
        return None
    subs = [p for p in d.iterdir() if p.is_dir() and (p.name[:1].isdigit() or p.name.startswith("android-"))]
    def key(p):
        return [int(x) if x.isdigit() else 0 for x in re.split(r"[.-]", p.name.replace("android-", ""))]
    return max(subs, key=key) if subs else None


def sdk_root():
    for name in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        p = _env_path(name)
        if p and p.is_dir():
            return p
    return DEPS / "android-sdk"


def build_tools():
    """Directory with aapt2, zipalign, apksigner and lib/d8.jar."""
    return _env_path("SNOTES_BUILD_TOOLS") or _newest(sdk_root() / "build-tools")


def android_jar():
    p = _env_path("SNOTES_ANDROID_JAR")
    if p:
        return p
    plat = _newest(sdk_root() / "platforms")
    return plat / "android.jar" if plat else None


def d8_jar():
    p = _env_path("SNOTES_D8_JAR")
    if p:
        return p
    bt = build_tools()
    return bt / "lib" / "d8.jar" if bt else None


def ndk_root():
    for name in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "SNOTES_NDK"):
        p = _env_path(name)
        if p and p.is_dir():
            return p
    return _newest(sdk_root() / "ndk")


def tool(name):
    bt = build_tools()
    if not bt or not (bt / name).exists():
        raise SystemExit(f"missing {name}: run ./setup.sh or set ANDROID_HOME / SNOTES_BUILD_TOOLS")
    return bt / name


def apktool():
    for p in (_env_path("SNOTES_APKTOOL"), DEPS / "apktool.jar"):
        if p and p.exists():
            return ["java", "-Xmx4g", "-jar", p] if p.suffix == ".jar" else [p]
    exe = shutil.which("apktool")
    if exe:
        return [exe]
    raise SystemExit("missing Apktool: run ./setup.sh or set SNOTES_APKTOOL")


def keystore():
    """keys/snotes.jks and its password from keys/keystore.properties (both made by setup.sh)."""
    ks = _env_path("SNOTES_KEYSTORE") or ROOT / "keys" / "snotes.jks"
    props = ROOT / "keys" / "keystore.properties"
    pw = os.environ.get("SNOTES_KEYSTORE_PASS")
    if not pw and props.exists():
        for line in props.read_text().splitlines():
            if line.startswith("password="):
                pw = line.split("=", 1)[1].strip()
    if not ks.exists() or not pw:
        raise SystemExit("missing signing key: run ./setup.sh (it makes keys/snotes.jks)")
    return ks, "pass:" + pw


def glshim_env():
    """Environment for glshim/build.sh: NDK clang, sysroot and compiler builtins."""
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin")}
    for k in ("SNOTES_CLANG", "SNOTES_SYSROOT", "SNOTES_BUILTINS"):
        if os.environ.get(k):
            env[k] = os.environ[k]
    ndk = ndk_root()
    if ndk:
        env["ANDROID_NDK_HOME"] = str(ndk)
    return env


class PatchError(Exception):
    pass


class Tree:
    Error = PatchError

    def __init__(self, root):
        self.root = Path(root)
        self._index = None

    def smali_dirs(self):
        return sorted(p for p in self.root.iterdir() if p.is_dir() and p.name.startswith("smali"))

    def class_file(self, desc):
        rel = desc.strip("L;") + ".smali"
        for d in self.smali_dirs():
            f = d / rel
            if f.exists():
                return f
        raise PatchError(f"class not found: {desc}")

    def classes_with(self, needle):
        out = []
        for d in self.smali_dirs():
            r = subprocess.run(["grep", "-rlF", "--include=*.smali", needle, str(d)],
                               capture_output=True, text=True)
            out += [Path(p) for p in r.stdout.splitlines() if p]
        return sorted(out)

    def read(self, path):
        return Path(path).read_text(encoding="utf-8")

    def write(self, path, text):
        Path(path).write_text(text, encoding="utf-8")

    def method_span(self, text, sig):
        m = re.search(r"^\.method [^\n]*\b" + re.escape(sig) + r"\n", text, re.M)
        if not m:
            raise PatchError(f"method not found: {sig}")
        end = text.index("\n.end method", m.end())
        return m.start(), end + len("\n.end method")

    def replace_method_body(self, desc, sig, body):
        f = self.class_file(desc)
        text = self.read(f)
        s, e = self.method_span(text, sig)
        header = text[s:text.index("\n", s) + 1]
        self.write(f, text[:s] + header + body.strip("\n") + "\n.end method" + text[e:])

    def stub_return(self, desc, sig, value):
        ret = sig[sig.rindex(")") + 1:]
        if ret == "V":
            body = "    .locals 0\n    return-void"
        elif ret in ("Z", "I", "B", "S", "C"):
            body = f"    .locals 1\n    const/4 v0, {value:#x}\n    return v0" if -8 <= value < 8 \
                else f"    .locals 1\n    const v0, {value:#x}\n    return v0"
        elif ret.startswith(("L", "[")) and value is None:
            body = "    .locals 1\n    const/4 v0, 0x0\n    return-object v0"
        else:
            raise PatchError(f"unsupported stub for {sig}")
        self.replace_method_body(desc, sig, body)

    def sub_once(self, path, pattern, repl, flags=re.M):
        text = self.read(path)
        new, n = re.subn(pattern, repl, text, flags=flags)
        if n != 1:
            raise PatchError(f"{path.name}: expected 1 match for {pattern!r}, got {n}")
        self.write(path, new)

    def sub_all(self, path, pattern, repl, flags=re.M, minimum=1):
        text = self.read(path)
        new, n = re.subn(pattern, repl, text, flags=flags)
        if n < minimum:
            raise PatchError(f"{path.name}: expected >= {minimum} matches for {pattern!r}, got {n}")
        self.write(path, new)
        return n


def run(cmd, **kw):
    print("+", " ".join(map(str, cmd)), flush=True)
    subprocess.run(list(map(str, cmd)), check=True, **kw)


def version_of(apk):
    out = subprocess.run([tool("aapt2"), "dump", "badging", apk], capture_output=True, text=True).stdout
    m = re.search(r"versionName='([^']+)'", out)
    return m.group(1) if m else Path(apk).stem


def decode(apk):
    dst = ROOT / "work" / f"notes-{version_of(apk)}"
    if dst.exists():
        shutil.rmtree(dst)
    run([*apktool(), "d", "-f", "-o", dst, apk])
    return dst


def load_patches():
    mods = []
    for f in sorted((ROOT / "patches").glob("[0-9]*.py")):
        spec = importlib.util.spec_from_file_location(f.stem, f)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        mods.append((f.stem, mod))
    return mods


def patch(tree_dir):
    tree = Tree(tree_dir)
    stamp = tree.root / ".snotes-patched"
    if stamp.exists():
        raise SystemExit(f"{tree.root} already patched; decode again first")
    failed = []
    for pid, mod in load_patches():
        try:
            mod.apply(tree)
            print(f"[ok]   {pid}: {mod.__doc__.strip().splitlines()[0]}")
        except PatchError as e:
            print(f"[FAIL] {pid}: {e}")
            failed.append(pid)
    stamp.write_text("\n".join(p for p, _ in load_patches()) + "\n")
    if failed:
        raise SystemExit(f"patches failed: {', '.join(failed)}")


def prune_abis(tree):
    lib = tree.root / "lib"
    for d in lib.iterdir() if lib.exists() else []:
        if d.name not in ABI_KEEP:
            shutil.rmtree(d)


def build(tree_dir):
    tree = Tree(tree_dir)
    prune_abis(tree)
    out = ROOT / "out"
    out.mkdir(exist_ok=True)
    name = tree.root.name
    raw, aligned, signed = out / f"{name}-unsigned.apk", out / f"{name}-aligned.apk", out / f"{name}-es2.apk"
    ks, pw = keystore()
    run([*apktool(), "b", "-o", raw, tree.root])
    run([tool("zipalign"), "-f", "-P", "16", "4", raw, aligned])
    run([tool("apksigner"), "sign", "--ks", ks, "--ks-pass", pw,
         "--key-pass", pw, "--out", signed, aligned])
    raw.unlink()
    aligned.unlink()
    print(f"built {signed}")
    return signed


def install(apk):
    """Chunked push: the N8000 dwc2 link resets on long transfers and crashes host adb."""
    import hashlib
    import tempfile
    data = Path(apk).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    chunk = 16 << 20
    remote = "/data/local/tmp/snotes"
    subprocess.run(["adb", "shell", f"rm -rf {remote} && mkdir -p {remote}"], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(0, len(data), chunk):
            part = Path(tmp) / f"p.{i // chunk:03d}"
            part.write_bytes(data[i:i + chunk])
            for attempt in range(5):
                subprocess.run(["adb", "wait-for-device"])
                ok = subprocess.run(["adb", "push", part, f"{remote}/{part.name}"], capture_output=True).returncode == 0
                size = subprocess.run(["adb", "shell", f"stat -c %s {remote}/{part.name}"],
                                      capture_output=True, text=True).stdout.strip()
                if ok and size == str(part.stat().st_size):
                    break
            else:
                raise SystemExit(f"push failed: {part.name}")
    got = subprocess.run(["adb", "shell", f"cd {remote} && cat p.* > base.apk && rm p.* && sha256sum base.apk"],
                         capture_output=True, text=True, check=True).stdout.split()[0]
    if got != digest:
        raise SystemExit("sha256 mismatch after push")
    run(["adb", "shell", f"pm install -r -g {remote}/base.apk; rm -rf {remote}"])
    verify()


def verify(pkg="com.samsung.android.app.notes"):
    """Run ART's verifier over the installed app and fail on rejected generated classes."""
    subprocess.run(["adb", "logcat", "-c"])
    subprocess.run(["adb", "shell", f"cmd package compile -m verify -f {pkg}"], capture_output=True)
    log = subprocess.run(["adb", "logcat", "-d"], capture_output=True, text=True).stdout
    bad = [l for l in log.splitlines() if ("Verification error" in l or "Rejecting" in l or "hard failure" in l)
           and ("snotes" in l or "com/samsung/android/feature" in l or "com.samsung.android" in l and "Sem" in l)]
    for l in bad[:20]:
        print("[verify]", l)
    if bad:
        raise SystemExit("ART verifier rejected generated classes")
    print("ART verify: generated classes ok")


def doctor():
    shim = _env_path("SNOTES_CLANG")
    rows = [("build-tools", build_tools()), ("android.jar", android_jar()), ("d8.jar", d8_jar()),
            ("NDK", ndk_root()) if not shim else ("shim clang", shim)]
    ok = True
    for name, p in rows:
        good = bool(p) and Path(p).exists()
        ok &= good
        print(f"{'ok' if good else 'MISSING':8} {name:12} {p or '-'}")
    for name, fn in (("Apktool", apktool), ("signing key", keystore)):
        try:
            v = fn()
            print(f"{'ok':8} {name:12} {v[0] if name == 'signing key' else ' '.join(map(str, v))}")
        except SystemExit as e:
            ok = False
            print(f"{'MISSING':8} {name:12} {e}")
    for exe in ("java", "javac", "zip", "adb"):
        w = shutil.which(exe)
        ok &= bool(w) or exe == "adb"
        print(f"{'ok' if w else 'MISSING':8} {exe:12} {w or '-'}")
    raise SystemExit(0 if ok else 1)


def main(argv):
    if len(argv) == 2 and argv[1] == "doctor":
        doctor()
    if len(argv) < 3:
        raise SystemExit(__doc__)
    cmd, arg = argv[1], argv[2]
    if cmd == "decode":
        decode(arg)
    elif cmd == "patch":
        patch(arg)
    elif cmd == "build":
        build(arg)
    elif cmd == "install":
        install(arg)
    elif cmd == "verify":
        verify(arg)
    elif cmd == "all":
        d = decode(arg)
        patch(d)
        build(d)
    else:
        raise SystemExit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
