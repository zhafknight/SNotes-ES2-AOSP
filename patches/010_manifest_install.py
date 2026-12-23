"""Manifest: drop Samsung-only install requirements, declare FGS types.

com.samsung.device is a required shared library and
com.samsung.feature.samsung_experience_mobile a required feature; neither
exists on LineageOS, so PackageManager refuses the install. Both become
optional. targetSdk stays as shipped.

With targetSdk >= 34 AOSP rejects startForeground() on services that declare
no foregroundServiceType (One UI tolerates it). Samsung's own services
without a type get dataSync, whose permission the app already holds.
"""
import re


def apply(t):
    m = t.root / "AndroidManifest.xml"
    t.sub_once(m, r'(<uses-library android:name="com\.samsung\.device" android:required=")true(")',
               r"\1false\2")
    t.sub_once(m, r'<uses-feature android:name="com\.samsung\.feature\.samsung_experience_mobile"\s*/>',
               '<uses-feature android:name="com.samsung.feature.samsung_experience_mobile" android:required="false"/>')
    text = t.read(m)

    def add_type(mo):
        tag = mo.group(0)
        if "foregroundServiceType" in tag or 'android:name="com.samsung.' not in tag:
            return tag
        return tag.replace("<service ", '<service android:foregroundServiceType="dataSync" ', 1)

    text, _ = re.subn(r"<service [^>]*>", add_type, text)
    if "android.permission.FOREGROUND_SERVICE_DATA_SYNC" not in text:
        raise t.Error("FOREGROUND_SERVICE_DATA_SYNC permission missing")
    t.write(m, text)
    n = len(re.findall(r'<uses-library [^>]*android:required="true"', text))
    if n:
        raise t.Error(f"{n} required uses-library entries remain")
