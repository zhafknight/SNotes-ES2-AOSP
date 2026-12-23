"""Samsung account: finish Notes' built-in web sign-in and serve its tokens in-process.

Without the Samsung Account app (com.osp.app.signin) Notes runs its account
manager in WEB mode: "Sign in" opens Samsung's own page (account.samsung.com)
inside Notes (SamsungAccountPrimaryLoginActivity). Samsung never finished that
mode: when the page succeeds, the WebViewClient reads access_token,
refresh_token, userId, the server addresses and the email from the final URL,
then logs "[SA] onAuthInfoReceived() : Not supported yet!" and drops them.

This patch compiles javasrc/snotes/sa (our code) into the APK and hooks three
places, all found by their log strings so they survive Samsung's renaming:

 1. The sign-in WebViewClient: after the "Not supported yet!" line, hand the
    final URL to snotes.sa.SaBridge.onWebSignIn, which keeps the login
    (tokens encrypted with an Android Keystore key, never logged).
 2. The "which Samsung account is signed in" helper (normally Android's
    account list, type com.osp.app.signin): ask SaBridge.accountName first.
 3. The account client (AuthApi) that binds the Samsung Account app's
    ISAService: when no service is connected, give it a proxy around
    SaBridge.binder(), an in-process ISAService that answers registerCallback
    and requestAccessToken from the stored login and renews the access token
    at <auth server>/auth/oauth2/token when it expires.

Your password only ever goes to Samsung's page.
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import snotes  # noqa: E402

JAVASRC = snotes.ROOT / "javasrc"

BRIDGE = "Lsnotes/sa/SaBridge;"
SIGNIN_LOG = "[SA] onAuthInfoReceived() : Not supported yet!"
ACCOUNT_LOG = "[SA] getSamsungAccount() : manager is null. please check the APK signing!"
AUTHAPI_LOG = "[SA] registerCallback() : mRegistrationCode is null and try again!"
LOGIN_ACTIVITY = "Lcom/samsung/android/support/senl/nt/app/account/SamsungAccountPrimaryLoginActivity;"

Error = RuntimeError  # replaced by the pipeline's PatchError in apply()


def _run(cmd):
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True)
    if r.returncode != 0:
        raise Error(f"{Path(str(cmd[0])).name} failed:\n{r.stdout[-1500:]}{r.stderr[-1500:]}")
    return r


def compile_java(t):
    """javasrc/snotes -> dex (d8) -> smali (Apktool's baksmali) -> last smali dir."""
    ANDROID_JAR, D8_JAR = snotes.android_jar(), snotes.d8_jar()
    for f in (ANDROID_JAR, D8_JAR):
        if not f or not f.exists():
            raise t.Error(f"missing build tool: {f}")
    with tempfile.TemporaryDirectory(prefix="snotes-java-") as tmp:
        tmp = Path(tmp)
        stub_cls, cls, dex, dec = tmp / "stub", tmp / "cls", tmp / "dex", tmp / "dec"
        for d in (stub_cls, cls, dex):
            d.mkdir()
        stubs = sorted(map(str, (JAVASRC / "stubs").rglob("*.java")))
        srcs = sorted(map(str, (JAVASRC / "snotes").rglob("*.java")))
        _run(["javac", "-nowarn", "--release", "8", "-d", stub_cls, "-cp", ANDROID_JAR, *stubs])
        _run(["javac", "-nowarn", "--release", "8", "-d", cls, "-cp", f"{ANDROID_JAR}:{stub_cls}", *srcs])
        classes = sorted(map(str, cls.rglob("*.class")))
        _run(["java", "-cp", D8_JAR, "com.android.tools.r8.D8", "--min-api", "29",
              "--lib", ANDROID_JAR, "--classpath", stub_cls, "--output", dex, *classes])
        apk = tmp / "classes.apk"
        _run(["zip", "-q", "-j", apk, dex / "classes.dex"])
        _run([*snotes.apktool(), "d", "-r", "-f", "-o", dec, apk])
        out = t.smali_dirs()[-1]
        n = 0
        for f in (dec / "smali").rglob("*.smali"):
            rel = f.relative_to(dec / "smali")
            if not str(rel).startswith("snotes/") and any((d / rel).exists() for d in t.smali_dirs()):
                continue  # e.g. a d8 annotation class Notes already has
            (out / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(f, out / rel)
            n += 1
    print(f"       compiled snotes/sa into {out.name}: {n} classes")


def _one_class_with(t, needle):
    found = t.classes_with(needle)
    if len(found) != 1:
        raise t.Error(f"expected one class containing {needle!r}, found {len(found)}")
    return found[0]


def _method_around(text, pos):
    a = text.rfind("\n.method ", 0, pos) + 1
    b = text.find("\n.end method", pos)
    if a <= 0 or b < 0:
        raise Error("anchor is not inside a method")
    return a, b


def hook_signin(t):
    f = _one_class_with(t, SIGNIN_LOG)
    text = t.read(f)
    anchor = text.find(SIGNIN_LOG)
    a, _ = _method_around(text, anchor)
    before = text[a:anchor]
    act = re.findall(r"check-cast (v\d+), " + re.escape(LOGIN_ACTIVITY), before)
    uri = re.findall(r"invoke-static \{p2\}, Landroid/net/Uri;->parse\(Ljava/lang/String;\)Landroid/net/Uri;\n"
                     r"(?:\s*\.line \d+\n)*\s*move-result-object (v\d+)", before)
    if not act or not uri:
        raise t.Error("sign-in handler changed shape: activity or URI register not found")
    # Insert after the Debugger call that logs the anchor string.
    m = re.compile(r"\n\s*invoke-static \{[^}]*\}, L[^;]+;->e\(Ljava/lang/String;Ljava/lang/String;\)V\n").search(text, anchor)
    if not m:
        raise t.Error("sign-in handler: log call after the anchor not found")
    hook = (f"\n    invoke-static {{{act[-1]}, {uri[-1]}}}, {BRIDGE}->onWebSignIn"
            "(Landroid/app/Activity;Landroid/net/Uri;)V\n")
    t.write(f, text[:m.end()] + hook.lstrip("\n") + text[m.end():])
    print(f"       sign-in result kept: {f.relative_to(t.root)} ({act[-1]}, {uri[-1]})")


def hook_account_name(t):
    f = _one_class_with(t, ACCOUNT_LOG)
    text = t.read(f)
    m = re.search(r"\.method public static \w+\(Landroid/content/Context;\)Ljava/lang/String;\n\s*\.locals (\d+)\n", text)
    if not m or text.find(ACCOUNT_LOG, m.end()) < 0:
        raise t.Error("account-name helper changed shape")
    if int(m.group(1)) < 1:
        raise t.Error("account-name helper has no local register")
    hook = (f"    invoke-static {{p0}}, {BRIDGE}->accountName(Landroid/content/Context;)Ljava/lang/String;\n"
            "    move-result-object v0\n"
            "    if-eqz v0, :snotes_sa_orig\n"
            "    return-object v0\n"
            "    :snotes_sa_orig\n")
    t.write(f, text[:m.end()] + hook + text[m.end():])
    print(f"       signed-in account answered by SaBridge: {f.relative_to(t.root)}")


def hook_service(t):
    """Every read of the ISAService connection in the SA clients falls back to our binder."""
    conn_file = _one_class_with(t, '"[SA] mISAContentBinder is null"')
    ctext = t.read(conn_file)
    log = ctext.find('"[SA] mISAContentBinder is null"')
    head = ctext[:log]
    asg = list(re.finditer(r"iput-object (v\d+), (?:p0|v\d+), (L[^;]+;)->(\w+):Ljava/lang/Object;", head))
    mk = list(re.finditer(r"new-instance (v\d+), (L[^;]+;)\n(?:\s*\.line \d+\n)*"
                          r"\s*invoke-direct \{\1\}, Ljava/lang/Object;-><init>\(\)V\n(?:\s*\.line \d+\n)*"
                          r"\s*iput-object (?:p\d+|v\d+), \1, \2->(\w+):Landroid/os/IBinder;", head))
    if not asg or not mk:
        raise t.Error("ISAService connection: proxy creation or field assignment not found")
    conn, cfield = asg[-1].group(2), asg[-1].group(3)
    proxy, bfield = mk[-1].group(2), mk[-1].group(3)
    helper = f""".class public final Lsnotes/sa/SaProxy;
.super Ljava/lang/Object;
.source "snotes"

# Notes' own ISAService proxy class ({proxy}) wrapped around SaBridge.binder().
.field private static sProxy:Ljava/lang/Object;

.method public static get()Ljava/lang/Object;
    .locals 2
    sget-object v0, Lsnotes/sa/SaProxy;->sProxy:Ljava/lang/Object;
    if-nez v0, :done
    new-instance v0, {proxy}
    invoke-direct {{v0}}, Ljava/lang/Object;-><init>()V
    invoke-static {{}}, {BRIDGE}->binder()Landroid/os/IBinder;
    move-result-object v1
    iput-object v1, v0, {proxy}->{bfield}:Landroid/os/IBinder;
    sput-object v0, Lsnotes/sa/SaProxy;->sProxy:Ljava/lang/Object;
    :done
    return-object v0
.end method
"""
    out = t.smali_dirs()[-1] / "snotes/sa/SaProxy.smali"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(helper)
    read = re.compile(r"(\n(\s*)iget-object (\w+), \w+, " + re.escape(f"{conn}->{cfield}:Ljava/lang/Object;") + r"\n)")
    total = 0
    for f in t.classes_with('"[SA] registerCallback()"'):
        text = t.read(f)
        n = [0]

        def add(m):
            n[0] += 1
            lbl = f":snotes_sa_{n[0]}"
            ind, reg = m.group(2), m.group(3)
            return (m.group(1) + f"{ind}if-nez {reg}, {lbl}\n"
                    f"{ind}invoke-static {{}}, Lsnotes/sa/SaProxy;->get()Ljava/lang/Object;\n"
                    f"{ind}move-result-object {reg}\n{ind}{lbl}\n")
        text = read.sub(add, text)
        if n[0]:
            t.write(f, text)
            total += n[0]
            print(f"       {f.relative_to(t.root)}: {n[0]} ISAService read(s) fall back to SaBridge")
    if total < 2:
        raise t.Error(f"expected the ISAService connection to be read in both SA clients, found {total} reads")
    print(f"       connection {conn}->{cfield}, proxy {proxy}->{bfield}")


MODE_ENUM = "Lcom/samsung/android/app/notes/sync/saccount/AccountSamsungType;"


def link_web_controller(t):
    """WEB mode builds the login controller without its account-client link; add it.

    The account manager's constructor builds the controller in both modes, but
    only LOCAL mode stores the auth client in it. The LOCAL code that the
    WEB gaps now run (controller.b(), the login-state refresh) uses that link.
    """
    cands = [c for c in t.classes_with(f"{MODE_ENUM}->WEB:")
             if "->hasSamsungAccountPackage(Landroid/content/Context;)Z" in t.read(c)]
    if len(cands) != 1:
        raise t.Error(f"account manager (chooses WEB/LOCAL): expected 1 class, found {len(cands)}")
    f = cands[0]
    text = t.read(f)
    ctor = re.search(r"\.method public constructor <init>\(I\)V\n.*?\n\.end method", text, re.S)
    if not ctor or f"{MODE_ENUM}->WEB:" not in ctor.group(0):
        raise t.Error("account manager constructor not found")
    body = ctor.group(0)
    local = body.index(f"->LOCAL:{MODE_ENUM}")
    web = body.index(f"->WEB:{MODE_ENUM}")
    lb = body[local:web]
    link = re.search(r"iget-object (v\d+), p0, (L[^;]+;->\w+:Ljava/lang/Object;)\n(?:\s*\.line \d+\n)*"
                     r"\s*check-cast \1, (L[^;]+;)\n.*?iput-object \1, (p\d+|v\d+), (L[^;]+;->\w+:Ljava/lang/Object;)\n",
                     lb, re.S)
    ctrl = re.search(r"invoke-direct \{(\w+), \w+\}, (L[^;]+;)-><init>\(Landroid/content/Context;\)V\n", body[web:])
    if not link or not ctrl or ctrl.group(1) != link.group(4):
        raise t.Error("account manager constructor changed shape")
    reg, src, typ, obj, dst = link.groups()
    tail = body[web + ctrl.end():]
    if re.search(rf"\b{reg}\b", tail.split("return-void")[0]):
        raise t.Error(f"register {reg} is in use after the WEB controller is built")
    add = (f"    iget-object {reg}, p0, {src}\n    check-cast {reg}, {typ}\n"
           f"    iput-object {reg}, {obj}, {dst}\n")
    at = web + ctrl.end()
    new_body = body[:at] + add + body[at:]
    t.write(f, text.replace(body, new_body, 1))
    print(f"       WEB-mode login controller linked to its auth client: {f.relative_to(t.root)}")


def fill_web_gaps(t):
    """Each WEB-mode "Not supported yet!" that sits in a LOCAL/else branch takes the LOCAL path.

    Sign-out gaps first clear the login kept by SaBridge.
    """
    gap = re.compile(r"(\n(\s*)sget-object (\w+), " + re.escape(MODE_ENUM) + r"->LOCAL:" + re.escape(MODE_ENUM) + r"\n"
                     r"(?:\s*\.line \d+\n)*)(\s*if-ne \w+, \3, (:\w+)\n)")
    total = 0
    for f in t.classes_with("Not supported yet!"):
        text = t.read(f)
        out, n, pos = [], 0, 0
        for m in gap.finditer(text):
            label = m.group(5)
            after = text.find(f"\n    {label}\n", m.end())
            if after < 0:
                continue
            nxt = text[after:after + 400]
            s = re.search(r'const-string[^\n]*"(\[SA\] (\w+)\(\) : Not supported yet!)"', nxt)
            if not s or text.find(".end method", m.end()) < after:
                continue
            ind = m.group(2)
            repl = m.group(1)
            if s.group(2) == "onLoggedOut":
                repl += f"{ind}invoke-static {{}}, {BRIDGE}->signOut()V\n"
            out.append(text[pos:m.start()] + repl)
            pos = m.end()
            n += 1
            print(f"       {f.relative_to(t.root)}: {s.group(2)}() now runs the LOCAL-mode code")
        if n:
            out.append(text[pos:])
            t.write(f, "".join(out))
            total += n
    if total < 3:
        raise t.Error(f"expected at least 3 WEB-mode gaps (login state, signed in, signed out), patched {total}")


def move_package_out(t, f):
    """Moves f's whole package (one directory, not subpackages) to the last smali dir.

    Each dex may reference at most 65,536 methods/fields; Notes' smali_classes2 is
    full, and the hooks add references. Moving the hooked package (Samsung
    Account client) into our own, nearly empty dex keeps every dex under the cap.
    """
    last = t.smali_dirs()[-1]
    src_root = next(d for d in t.smali_dirs() if d in f.parents)
    if src_root == last:
        return
    pkg = f.parent.relative_to(src_root)
    dst = last / pkg
    dst.mkdir(parents=True, exist_ok=True)
    moved = 0
    for g in sorted((src_root / pkg).glob("*.smali")):
        if (dst / g.name).exists():
            raise t.Error(f"cannot move {g.name}: already in {last.name}/{pkg}")
        g.rename(dst / g.name)
        moved += 1
    print(f"       moved package {pkg} ({moved} classes) from {src_root.name} to {last.name}")


def enable_account_features(t):
    """Notes hides sync (and sign-in) unless the Samsung Account app is installed.

    DeviceUtils.isSupportedAccount(Context) checks for that package; the account
    now lives inside Notes, so it always answers true. Only the result changes,
    so no new references are added and the class stays in its own dex.
    """
    cands = [c for c in t.classes_with("getDeviceSyncError : false <- No account package!")]
    if len(cands) != 1:
        raise t.Error(f"sync check class: expected 1, found {len(cands)}")
    f = cands[0]
    text = t.read(f)
    m = re.search(r"(\.method [^\n]*isSupportedAccount\(Landroid/content/Context;\)Z\n)(.*?)(\.end method)", text, re.S)
    if not m:
        raise t.Error("isSupportedAccount(Context) not found")
    body = "    .locals 1\n\n    const/4 v0, 0x1\n\n    return v0\n"
    t.write(f, text[:m.start(2)] + body + text[m.end(2):])
    print(f"       sync and sign-in shown without the Samsung Account app: {f.relative_to(t.root)}")


def hook_bind(t):
    """Notes connects to the Samsung Account app with bindService(); route it to SaBridge."""
    f = _one_class_with(t, '"com.msc.action.samsungaccount.REQUEST_SERVICE"')
    text = t.read(f)
    pairs = [
        (r"invoke-virtual \{(\w+), \w+, (\w+), \w+\}, Landroid/content/Context;->bindService\(Landroid/content/Intent;Landroid/content/ServiceConnection;I\)Z",
         rf"invoke-static {{\1, \2}}, {BRIDGE}->bind(Landroid/content/Context;Landroid/content/ServiceConnection;)Z"),
        (r"invoke-virtual \{(\w+), (\w+)\}, Landroid/content/Context;->unbindService\(Landroid/content/ServiceConnection;\)V",
         rf"invoke-static {{\1, \2}}, {BRIDGE}->unbind(Landroid/content/Context;Landroid/content/ServiceConnection;)V"),
    ]
    for pat, rep in pairs:
        text, n = re.subn(pat, rep, text)
        if n != 1:
            raise t.Error(f"{f.name}: expected 1 match for {pat[:40]}..., found {n}")
    t.write(f, text)
    print(f"       Samsung Account bind/unbind served in-process: {f.relative_to(t.root)}")


SYNC_PERMISSIONS = ("android.permission.GET_ACCOUNTS", "android.permission.READ_PHONE_STATE")


def declare_sync_permissions(t):
    """Notes' sync checks two runtime permissions its manifest never declares; declare them."""
    f = t.root / "AndroidManifest.xml"
    text = t.read(f)
    add = "".join(f'    <uses-permission android:name="{p}"/>\n'
                  for p in SYNC_PERMISSIONS if f'android:name="{p}"' not in text)
    if add:
        m = re.search(r"\n(\s*)<uses-permission ", text)
        if not m:
            raise t.Error("no <uses-permission> in the manifest")
        text = text[:m.start() + 1] + add + text[m.start() + 1:]
        t.write(f, text)
    print(f"       sync permissions declared: {', '.join(p.rsplit('.', 1)[1] for p in SYNC_PERMISSIONS)}")


def apply(t):
    global Error
    Error = t.Error
    touched = set()
    write = t.write

    def recording_write(path, text):
        touched.add(Path(path))
        write(path, text)
    t.write = recording_write
    try:
        compile_java(t)
        hook_signin(t)
        hook_account_name(t)
        hook_service(t)
        hook_bind(t)
        link_web_controller(t)
        fill_web_gaps(t)
    finally:
        t.write = write
    # Notes' dex files are at the 65,536-reference cap; every package that now
    # calls our code moves into our own dex, which has room.
    enable_account_features(t)
    declare_sync_permissions(t)
    done = set()
    for f in sorted(touched):
        if f.exists() and f.parent not in done:
            done.add(f.parent)
            move_package_out(t, f)
