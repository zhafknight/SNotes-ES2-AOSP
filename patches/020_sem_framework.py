"""SEM framework: shim Samsung-only framework members and stub missing classes.

Generated from the decoded tree on every run, so new references in later
releases are covered without editing this file:

* reads of Samsung-only fields on AOSP classes become constants,
  writes are dropped;
* calls to Samsung-only methods on AOSP classes are redirected to
  Lsnotes/SemShim; (AOSP equivalents where one exists, defaults otherwise);
* com.samsung.* / com.sec.* / android.*Sem* classes the APK references but
  does not ship are emitted as stubs that link and report "unsupported".
"""
import re
from pathlib import Path

SHIM = "Lsnotes/SemShim;"
EXTERNAL = re.compile(r"L((?:com/samsung|com/sec)/[A-Za-z0-9_/$]+|android/[a-z0-9_/]*/Sem[A-Za-z0-9_$]*);")
AOSP_OWNER = r"L(?:android|java|dalvik)/[A-Za-z0-9_/$]+;"
SEM_NAME = r"(?:sem|SEM_|mSem)[A-Za-z0-9_]*"

# Shim bodies with real behaviour. Key: "Owner->name(params)ret" as written
# in the call site; registers: p0 = receiver for instance calls.
SHIM_BODIES = {
    "Landroid/os/UserHandle;->semGetMyUserId()I": """
    .locals 1
    invoke-static {}, Landroid/os/Process;->myUserHandle()Landroid/os/UserHandle;
    move-result-object v0
    invoke-virtual {v0}, Landroid/os/UserHandle;->hashCode()I
    move-result v0
    return v0""",
    "Landroid/os/UserHandle;->semGetCallingUserId()I": """
    .locals 1
    invoke-static {}, Landroid/os/Binder;->getCallingUserHandle()Landroid/os/UserHandle;
    move-result-object v0
    invoke-virtual {v0}, Landroid/os/UserHandle;->hashCode()I
    move-result v0
    return v0""",
    "Landroid/os/UserHandle;->semGetIdentifier()I": """
    .locals 1
    invoke-virtual {p0}, Landroid/os/UserHandle;->hashCode()I
    move-result v0
    return v0""",
    "Landroid/provider/Settings$System;->semGetIntForUser(Landroid/content/ContentResolver;Ljava/lang/String;II)I": """
    .locals 1
    invoke-static {p0, p1, p2}, Landroid/provider/Settings$System;->getInt(Landroid/content/ContentResolver;Ljava/lang/String;I)I
    move-result v0
    return v0""",
    "Landroid/view/View;->semSetPointerIcon(ILandroid/view/PointerIcon;)V": """
    .locals 0
    invoke-virtual {p0, p2}, Landroid/view/View;->setPointerIcon(Landroid/view/PointerIcon;)V
    return-void""",
    "Landroid/media/MediaPlayer;->semSeekTo(II)V": """
    .locals 2
    int-to-long v0, p1
    invoke-virtual {p0, v0, v1, p2}, Landroid/media/MediaPlayer;->seekTo(JI)V
    return-void""",
    "Landroid/os/storage/StorageVolume;->semGetPath()Ljava/lang/String;": """
    .locals 1
    invoke-virtual {p0}, Landroid/os/storage/StorageVolume;->getDirectory()Ljava/io/File;
    move-result-object v0
    if-nez v0, :have
    const/4 v0, 0x0
    return-object v0
    :have
    invoke-virtual {v0}, Ljava/io/File;->getPath()Ljava/lang/String;
    move-result-object v0
    return-object v0""",
    "Landroid/os/PowerManager;->semGoToSleep(J)V": """
    .locals 0
    return-void""",
    "Landroid/app/Activity;->semExitMultiWindowMode()Z": """
    .locals 1
    const/4 v0, 0x0
    return v0""",
}


def parse_params(desc):
    out, i = [], 0
    while i < len(desc):
        j = i
        while desc[j] == "[":
            j += 1
        if desc[j] == "L":
            j = desc.index(";", j)
        out.append(desc[i:j + 1])
        i = j + 1
    return out


def default_return(ret, regs_hint="v0"):
    if ret == "V":
        return "    .locals 0\n    return-void"
    if ret in ("J", "D"):
        return "    .locals 2\n    const-wide/16 v0, 0x0\n    return-wide v0"
    if ret in ("Z", "B", "S", "C", "I", "F"):
        return "    .locals 1\n    const/4 v0, 0x0\n    return v0"
    return "    .locals 1\n    const/4 v0, 0x0\n    return-object v0"


def smali_files(t):
    for d in t.smali_dirs():
        yield from d.rglob("*.smali")


def defined_classes(t):
    out = set()
    for d in t.smali_dirs():
        for f in d.rglob("*.smali"):
            out.add("L" + str(f.relative_to(d))[:-6] + ";")
    return out


FIELD_OP = re.compile(r"^(\s+)([is])(get|put)(-wide|-object|-boolean|-byte|-char|-short)? ([vp]\d+), (?:[vp]\d+, )?"
                      r"(" + AOSP_OWNER + r")->(" + SEM_NAME + r"):(\S+)$", re.M)
INVOKE = re.compile(r"^(\s+)invoke-(virtual|static|direct|interface)(/range)? \{([^}]*)\}, "
                    r"(" + AOSP_OWNER + r")->(" + SEM_NAME + r")\(([^)]*)\)(\S+)$", re.M)


def rewrite_field(m):
    indent, _, op, width, reg = m.group(1), m.group(2), m.group(3), m.group(4), m.group(5)
    if op == "put":
        return f"{indent}nop"
    if width == "-wide":
        return f"{indent}const-wide/16 {reg}, 0x0"
    return f"{indent}const/4 {reg}, 0x0" if reg[1:].isdigit() and int(reg[1:]) < 16 and reg[0] == "v" \
        else f"{indent}const {reg}, 0x0"


def apply(t):
    defined = defined_classes(t)
    shims = {}
    refs = {}
    for f in smali_files(t):
        text = f.read_text(encoding="utf-8")
        if "sem" not in text and "SEM_" not in text and "com/samsung" not in text and "com/sec" not in text:
            continue
        new = FIELD_OP.sub(rewrite_field, text)

        def rewrite_invoke(m):
            indent, kind, rng, regs, owner, name, params, ret = m.groups()
            key = f"{owner}->{name}({params}){ret}"
            sparams = params if kind == "static" else owner + params
            sname = (owner[1:-1].replace("/", "_").replace("$", "_") + "_" + name)
            shims[key] = (sname, sparams, ret, kind == "static")
            return f"{indent}invoke-static{rng or ''} {{{regs}}}, {SHIM}->{sname}({sparams}){ret}"

        new = INVOKE.sub(rewrite_invoke, new)
        if new != text:
            f.write_text(new, encoding="utf-8")
        for m in EXTERNAL.finditer(new):
            c = "L" + m.group(1) + ";"
            if c not in defined:
                refs.setdefault(c, None)

    out_dir = t.root / "smali_classes_snotes"
    if out_dir.exists():
        raise t.Error("smali_classes_snotes already exists")
    write_shim(out_dir, shims)
    write_stubs(t, out_dir, set(refs), defined)
    rename_dex_dir(t, out_dir)


def rename_dex_dir(t, out_dir):
    n = 2
    while (t.root / f"smali_classes{n}").exists():
        n += 1
    out_dir.rename(t.root / f"smali_classes{n}")


def write_shim(out_dir, shims):
    lines = [".class public final Lsnotes/SemShim;", ".super Ljava/lang/Object;", ""]
    for key, (sname, sparams, ret, _) in sorted(shims.items()):
        body = SHIM_BODIES.get(key, default_return(ret))
        lines += [f".method public static {sname}({sparams}){ret}", body.strip("\n"), ".end method", ""]
    p = out_dir / "snotes/SemShim.smali"
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text("\n".join(lines), encoding="utf-8")


MEMBER = re.compile(r"(invoke-(?:virtual|static|direct|interface|super)(?:/range)?) \{[^}]*\}, (L[^;]+;)->([^(]+)\(([^)]*)\)(\S+)")
FIELD = re.compile(r"([is](?:get|put)[-a-z]*) [^L]*?(L[^;]+;)->([A-Za-z0-9_$]+):(\S+)")
SUPER = re.compile(r"^\.(super|implements) (L[^;]+;)", re.M)


def collect_usage(t, wanted):
    use = {c: {"methods": {}, "fields": {}, "iface": False, "extended": False, "outer": None} for c in wanted}
    for f in smali_files(t):
        text = f.read_text(encoding="utf-8")
        if not any(c in text for c in wanted if c.startswith("Lcom/samsung") or c.startswith("Lcom/sec")) \
                and "/Sem" not in text:
            continue
        for kind, c in SUPER.findall(text):
            if c in use:
                use[c]["iface" if kind == "implements" else "extended"] = True
        for op, c, name, params, ret in MEMBER.findall(text):
            if c in use:
                static = "static" in op
                if "interface" in op:
                    use[c]["iface"] = True
                use[c]["methods"][(name, params, ret)] = static
        for op, c, name, typ in FIELD.findall(text):
            if c in use:
                use[c]["fields"][(name, typ)] = op.startswith("s")
    return use


def write_stubs(t, out_dir, missing, defined):
    # parents of nested classes must exist too
    for c in list(missing):
        inner = c[1:-1]
        while "$" in inner:
            inner = inner.rsplit("$", 1)[0]
            missing.add("L" + inner + ";")
    missing -= defined
    use = collect_usage(t, missing)
    for c, u in sorted(use.items()):
        is_stub_binder = c.endswith("$Stub;")
        iface = u["iface"] and not is_stub_binder
        super_ = "Landroid/os/Binder;" if is_stub_binder else "Ljava/lang/Object;"
        hdr = [f".class public {"interface abstract " if iface else ("abstract " if is_stub_binder else "")}{c}", f".super {'Ljava/lang/Object;' if iface else super_}"]
        if is_stub_binder:
            parent = "L" + c[1:-1].rsplit("$", 1)[0] + ";"
            if parent in use:
                hdr.append(f".implements {parent}")
                use[parent]["iface"] = True
        body = [""]
        for (name, typ), static in sorted(u["fields"].items()):
            body.append(f".field public {'static ' if static else ''}{name}:{typ}")
        body.append("")
        ctors = {k for k, s in u["methods"].items() if k[0] == "<init>"}
        if not iface:
            ctors.add(("<init>", "", "V"))
            for (_, params, _) in sorted(ctors):
                nregs = 1 + sum(2 if p in ("J", "D") else 1 for p in parse_params(params))
                body += [f".method public constructor <init>({params})V", "    .locals 0",
                         f"    invoke-direct {{p0}}, {super_}-><init>()V", "    return-void", ".end method", ""]
        for (name, params, ret), static in sorted(u["methods"].items()):
            if name in ("<init>", "<clinit>"):
                continue
            if iface and not static:
                body += [f".method public abstract {name}({params}){ret}", ".end method", ""]
                continue
            plist = parse_params(params)
            if ret == c and static and not iface:
                impl = f"    .locals 1\n    new-instance v0, {c}\n    invoke-direct {{v0}}, {c}-><init>()V\n    return-object v0"
            elif plist and plist[-1] == ret and name.startswith("get") and ret not in ("J", "D"):
                base = 0 if static else 1
                idx = base + sum(2 if p in ("J", "D") else 1 for p in plist[:-1])
                op = "return-object" if ret.startswith(("L", "[")) else "return"
                impl = f"    .locals 0\n    {op} p{idx}"
            else:
                impl = default_return(ret)
            body += [f".method public {'static ' if static else ''}{name}({params}){ret}", impl, ".end method", ""]
        p = out_dir / (c[1:-1] + ".smali")
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text("\n".join(hdr + body), encoding="utf-8")
    print(f"       {len(use)} SEM stub classes")
