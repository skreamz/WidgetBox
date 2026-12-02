package org.widgetbox.app;

import android.content.res.Configuration;
import android.os.Bundle;
import android.util.Log;

import org.libsdl.app.SDLActivity;

/**
 * The activity of every WidgetBox Android app. SDL links statically into the app's single shared
 * library (wb_add_app), named by the Gradle resource wb_main_library. In a debug build only, the
 * intent extra wb_args (whitespace-separated) becomes main's argv after the program name (the
 * smoke script passes flags this way). The activity is exported (it is the launcher activity), so
 * any app could start it with extras: a release build ignores wb_args, and main gets no arguments.
 */
public class WidgetBoxActivity extends SDLActivity {
    // UI thread only. Set by a destroy that re-creates (a configuration change), read by the next
    // onCreate.
    private static boolean sRecreating;
    // UI thread only. The native host parked before SDL's pause was sent (onPause).
    private static boolean sHostParked;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        final boolean recreating = sRecreating;
        sRecreating = false;
        final Thread sdlThread = mSDLThread;
        super.onCreate(savedInstanceState);
        if (recreating && sdlThread != null) {
            mSDLThread = sdlThread;  // SDL.initialize() nulled it: resume this main, start none
            if (sHostParked) {
                // The old activity's pause is still queued, but was counted on the lifecycle
                // semaphore super.onCreate replaced: the resume drops it, the pause queues it again
                // on the new one, so the host takes it once released and waits for the resume
                // SDL sends when the new surface is ready.
                nativeResume();
                nativePause();
            }
            Log.v("WidgetBoxActivity", "re-created; SDL thread kept, host parked: " + sHostParked);
            WidgetBoxNative.activityRecreated(this);
        }
        sHostParked = false;
    }

    @Override
    protected void onPause() {
        if (isChangingConfigurations()) {
            sHostParked = WidgetBoxNative.recreationStarting();
            Log.v("WidgetBoxActivity", "re-creation starts; host parked: " + sHostParked);
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (isChangingConfigurations() && !mBrokenLibraries && !mSDLMainFinished && mSDLThread != null
                && mSDLThread.isAlive()) {
            sRecreating = true;
            mBrokenLibraries = true;  // SDL's onDestroy then skips the quit
            try {
                super.onDestroy();
            } finally {
                mBrokenLibraries = false;
            }
            return;
        }
        super.onDestroy();
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { getString(R.string.wb_main_library) };
    }

    @Override
    protected String[] getArguments() {
        if ((getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0)
            return new String[0];
        String args = getIntent() != null ? getIntent().getStringExtra("wb_args") : null;
        if (args == null || args.trim().isEmpty()) return new String[0];
        return args.trim().split("\\s+");
    }

    // The font scale is part of the configuration (configChanges lists fontScale, so it arrives
    // here instead of re-creating the activity): widgetbox::native re-reads it.
    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        WidgetBoxNative.settingsChanged();
    }
}
