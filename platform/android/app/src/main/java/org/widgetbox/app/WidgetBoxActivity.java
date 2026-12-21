package org.widgetbox.app;

import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Bundle;
import android.util.Log;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

/**
 * The activity of every WidgetBox Android app. SDL links statically into the app's single shared
 * library (wb_add_app), named by the Gradle resource wb_main_library. In a debug build only, the
 * intent extra wb_args (whitespace-separated) becomes main's argv after the program name (the
 * smoke script passes flags this way). The activity is exported (it is the launcher activity), so
 * any app could start it with extras: a release build ignores wb_args, and main gets no arguments.
 */
public class WidgetBoxActivity extends SDLActivity {
    private static final String TAG = "WidgetBoxActivity";

    // UI thread only.
    // An activity of this class was created in this process (an SDL main ran or runs).
    private static boolean sCreated;
    // onDestroy kept SDL's main running for the next onCreate (an activity re-creation).
    private static boolean sRecreating;
    // The native host is parked outside SDL's event pump (WidgetBoxNative.recreationStarting).
    private static boolean sHostParked;
    // It parked before SDL's pause was sent (onPause): that pause is still queued.
    private static boolean sPausePending;

    /*
     * Activity re-creation (a configuration change configChanges does not list) keeps the app
     * running. It relies on SDL 3.4.18 internals (src/sdl3/app.cpp asserts the version):
     *  - SDLActivity.onDestroy skips its quit while mBrokenLibraries is true;
     *  - the new onCreate's SDL.initialize() nulls mSDLThread (restored here, so SDL resumes this
     *    main instead of starting a second one) and its nativeSetupJNI replaces the native
     *    lifecycle semaphore: a host thread waiting on the old one never wakes, so the host is
     *    parked outside SDL's event pump (WidgetBoxNative) before that, and released after;
     *  - SDL's lifecycle event queue outlives the semaphore that counts it; nativeResume drops a
     *    queued pause without signalling, nativePause queues one and signals it (see onCreate);
     *    wake and low-memory events are queued at most once each.
     * When the host cannot be parked, the re-creation ends the app as SDL alone would.
     */
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        final boolean kept = sRecreating;
        sRecreating = false;
        if (sCreated && !kept) {
            // An earlier SDL main ran in this process (it returned, or its activity was destroyed
            // without being kept): SDL 3.4.18's own answer, as without
            // SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, never a second main in a warm process.
            Log.v(TAG, "activity finished: an SDL main already ran in this process");
            System.exit(0);
            return;
        }
        sCreated = true;
        final Thread sdlThread = mSDLThread;
        super.onCreate(savedInstanceState);
        if (kept) {
            mSDLThread = sdlThread;  // SDL.initialize() nulled it: resume this main, start none
            // SDL's lifecycle queue survives, but every event in it was counted on the old
            // semaphore: the old activity's pause (when the host parked in onPause), and at most
            // one wake and one low-memory event (both deduplicated) queued while it was parked.
            // A missing count leaves an event behind for good; a spare count is harmless (the
            // host finds nothing and waits again). So: drop the pause, add two spare counts (a
            // pause cancelled by a resume keeps its count), then queue one pause, counted: the
            // host takes it once released, and SDL's resume follows when the new surface is ready.
            if (sPausePending) nativeResume();
            for (int i = 0; i < 2; ++i) {
                nativePause();
                nativeResume();
            }
            nativePause();
            Log.v(TAG, "activity re-created; SDL thread kept");
            WidgetBoxNative.activityRecreated(this);
        }
        sHostParked = false;
        sPausePending = false;
    }

    /*
     * onPause of an activity about to be re-created. minSdk is 26, so SDL sends its pause from
     * onStop (mHasMultiWindow) and its resume once the surface is ready, onStart and the focus
     * permitting (handleNativeState); mCurrentNativeState says what it sent last.
     *  - RESUMED (the usual case): the host runs. It parks, and SDL's pause, sent from onStop after
     *    this, waits in the queue (sPausePending) for the new onCreate.
     *  - Not RESUMED: the host may be inside SDL's pause, where only a resume wakes it (SDL's wake
     *    event does not end a blocking pause, so awaitPark alone would time out, and the app end).
     *    This is the case after a kept re-creation until the new surface's resume (INIT: onCreate
     *    queued a pause the host takes once released), and when SDL paused this activity already
     *    (PAUSED). recreationStarting then sends a resume after the park request: the host wakes
     *    from the pause it took (or the pause it has not taken yet is dropped from the queue, its
     *    count left spare) and parks at its next poll(), before it draws. Afterwards nothing
     *    paused is in the queue. SDL's own pause follows from onStop unless its state is PAUSED
     *    already (handleNativeState drops a repeat): only then is no pause pending.
     * onCreate's accounting then holds as before: it drops a pending pause, adds spare counts and
     * queues one counted pause for the released host.
     */
    @Override
    protected void onPause() {
        if (isChangingConfigurations()) {
            final boolean sdlResumed = mCurrentNativeState == NativeState.RESUMED;
            final boolean sdlPaused = mCurrentNativeState == NativeState.PAUSED;
            sHostParked = WidgetBoxNative.recreationStarting(!sdlResumed);
            sPausePending = sHostParked && !sdlPaused;
            Log.v(TAG, "re-creation starts in onPause; host parked: " + sHostParked
                    + (sdlResumed ? "" : " (resumed first)"));
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (isChangingConfigurations() && !mBrokenLibraries && !mSDLMainFinished && mSDLThread != null
                && mSDLThread.isAlive()) {
            if (!sHostParked) {
                // No park in onPause: the activity was already paused or stopped (HOME, a dialog,
                // multi-window), or the park timed out. The host may be blocked in SDL's pause on
                // the semaphore the new onCreate replaces: a resume wakes it (dropping a pause it
                // has not taken yet), and it parks before drawing.
                sHostParked = WidgetBoxNative.recreationStarting(mCurrentNativeState == NativeState.PAUSED);
                sPausePending = false;
                Log.v(TAG, "re-creation starts in onDestroy; host parked: " + sHostParked);
            }
            if (sHostParked) {
                sRecreating = true;
                mBrokenLibraries = true;  // SDL's onDestroy then skips the quit
                try {
                    super.onDestroy();
                } finally {
                    mBrokenLibraries = false;
                }
                return;
            }
        }
        super.onDestroy();  // SDL's quit; a new onCreate in this process then exits
    }

    // The name a system Save picker offers (widgetbox::sdl3's file_picker_android.cpp sets it just
    // before SDL's showFileDialog and clears it just after, on SDL's thread): SDL's Java starts
    // ACTION_CREATE_DOCUMENT without Intent.EXTRA_TITLE.
    private static volatile String sNextDocumentTitle;

    static void setNextDocumentTitle(String title) {
        sNextDocumentTitle = title;
    }

    @Override
    public void startActivityForResult(Intent intent, int requestCode, Bundle options) {
        final String title = sNextDocumentTitle;
        if (title != null && Intent.ACTION_CREATE_DOCUMENT.equals(intent.getAction())
                && !intent.hasExtra(Intent.EXTRA_TITLE)) {
            sNextDocumentTitle = null;
            intent.putExtra(Intent.EXTRA_TITLE, title);
        }
        super.startActivityForResult(intent, requestCode, options);
    }

    // SDL's hook for its surface: a WidgetBoxSurface (accessibility, Layer 4e). Each onCreate, a
    // re-creation's too, builds a new one.
    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new WidgetBoxSurface(context);
    }

    /** The current activity's surface (UI thread), null before SDL made one or after it went. */
    static WidgetBoxSurface widgetBoxSurface() {
        SDLSurface s = mSurface;
        return s instanceof WidgetBoxSurface ? (WidgetBoxSurface) s : null;
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { getString(R.string.wb_main_library) };
    }

    // The app chose an orientation at run time (WidgetBoxNative.setOrientation): SDL's requests, on
    // its own thread, no longer apply. Kept for the process, so also across a re-creation.
    private static volatile boolean sOrientationSet;

    static void keepOrientation() {
        sOrientationSet = true;
    }

    // SDL requests an orientation from the window's size and its hint at run time, which would
    // override the manifest's screenOrientation. The string resource wb_orientations (written by
    // wb_add_app's generated project from ORIENTATIONS) replaces the hint when it is non-empty. It
    // is looked up by name: the legacy platform/android project has no such resource, and keeps
    // SDL's own behaviour.
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        if (sOrientationSet) return;
        int id = getResources().getIdentifier("wb_orientations", "string", getPackageName());
        if (id != 0) {
            String orientations = getString(id);
            if (!orientations.isEmpty()) {
                super.setOrientationBis(w, h, resizable, orientations);
                return;
            }
        }
        super.setOrientationBis(w, h, resizable, hint);
    }

    @Override
    protected String[] getArguments() {
        if ((getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0)
            return new String[0];
        String args = getIntent() != null ? getIntent().getStringExtra("wb_args") : null;
        if (args == null || args.trim().isEmpty()) return new String[0];
        return args.trim().split("\\s+");
    }

    // The font scale and the display's density are part of the configuration (configChanges
    // lists fontScale and density, so a change arrives here instead of re-creating the activity):
    // widgetbox::native re-reads them, and the App re-scales its windows to the new density.
    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        WidgetBoxNative.settingsChanged();
    }
}
