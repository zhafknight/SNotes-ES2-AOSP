"""Voice recorder: fix the AOSP MediaRecorder fallback.

Notes records through Samsung's recorder and falls back to
composer/voice/mediaRecorder/AndroidMediaRecorder when that is unavailable
(never on Samsung devices, always possible here). That class's constructor
creates its async task with `new AndroidMediaRecorder()` instead of `this`,
so constructing it recurses until StackOverflowError (seen when tapping the
voice recorder). The self-instantiation inside <init> is replaced by p0.
"""
import re

CLS = "Lcom/samsung/android/sdk/composer/voice/mediaRecorder/AndroidMediaRecorder;"


def apply(t):
    f = t.class_file(CLS)
    text = t.read(f)
    a, b = t.method_span(text, "constructor <init>()V")
    body = text[a:b]
    pat = re.compile(
        r"    new-instance (v\d+), " + re.escape(CLS) + r"\n(?:\s*\.line \d+\n|\s*\n)*"
        r"    invoke-direct \{\1\}, " + re.escape(CLS) + r"-><init>\(\)V\n"
        r"((?:\s*\.line \d+\n|\s*\n)*    invoke-direct \{(v\d+), )\1(\}, [^\n]*-><init>\(" + re.escape(CLS) + r"\)V\n)"
    )
    new, n = pat.subn(lambda m: m.group(2) + "p0" + m.group(4), body)
    if n == 0:
        if re.search(r"new-instance v\d+, " + re.escape(CLS), body):
            raise t.Error("AndroidMediaRecorder.<init> changed shape: check for self-recursion by hand")
        print("       AndroidMediaRecorder.<init> no longer self-instantiates: nothing to fix")
        return
    t.write(f, text[:a] + new + text[b:])
    print(f"       AndroidMediaRecorder.<init>: {n} self-instantiation(s) replaced by this")
