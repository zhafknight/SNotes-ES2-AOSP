package com.samsung.android.support.senl.nt.platform.framework.support;

import android.content.Context;

/** Compile-time stand-in for Notes' own class; not packed into the APK. */
public final class BaseUtils {
    public static Context getApplicationContext() {
        throw new UnsupportedOperationException("stub");
    }
}
