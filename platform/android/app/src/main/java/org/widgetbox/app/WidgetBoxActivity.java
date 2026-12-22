package org.widgetbox.app;

import android.app.Activity;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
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
    // onPause's park failed after it sent SDL a resume while SDL was PAUSED: no pause follows, so
    // onDestroy sends no second resume (RecreationLogic.resumedWithNoPauseToCome).
    private static boolean sResumedNoPause;

    /*
     * Activity re-creation (a configuration change configChanges does not list, or a call of
     * Activity.recreate()) keeps the app running, however many come and however close together. It relies on SDL 3.4.18 internals (src/sdl3/app.cpp asserts the version):
     *  - SDLActivity.onDestroy skips its quit while mBrokenLibraries is true;
     *  - the new onCreate's SDL.initialize() nulls mSDLThread (restored here, so SDL resumes this
     *    main instead of starting a second one) and its nativeSetupJNI replaces the native
     *    lifecycle semaphore: a host thread waiting on the old one never wakes, so the host is
     *    parked outside SDL's event pump (WidgetBoxNative) before that, and released after;
     *  - SDL's lifecycle event queue outlives the semaphore that counts it; nativeResume drops a
     *    queued pause without signalling, nativePause queues one and signals it (see onCreate);
     *    wake and low-memory events are queued at most once each.
     * When the host cannot be parked, the re-creation ends the app as SDL alone would. Nothing is
     * parked unless SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY is set (sdlKeepsMain): without it
     * SDL's own onCreate ends the process, so a parked host would be killed without SDL's quit.
     * wb::App and sdl3::NativeLink set it; a host that attaches no native module gets SDL's
     * behaviour, a quit and then the end of the process.
     *
     * What keeps a destroyed activity alive across a kept re-creation (SDL 3.4.18; SDL undoes
     * none of it because it expects the process to end), checked in SDLActivity.onCreate and
     * onDestroy and the classes they call:
     *  - the clipboard: onCreate makes a new SDLClipboardHandler, which adds itself to the
     *    activity's ClipboardManager (created with the activity as its context). The manager hands
     *    the system a binder stub, a GC root, so the handler, the manager and the whole destroyed
     *    activity stay (about 345 KB each, 1 local binder: what the downstream report measured).
     *    Removing the listener is not enough: the manager keeps its own service-listener stub
     *    (ClipboardManager$1, this$0 the manager, whose mContext is the activity) registered with
     *    system_server, a JNI global until system_server drops its proxy, which it may never do
     *    while the app runs (a device heap dump after 6 re-creations showed exactly that chain).
     *    Fixed in two parts: getSystemService(CLIPBOARD_SERVICE) here returns the application's
     *    ClipboardManager (SDLClipboardHandler asks SDL.getContext(), this activity, for it), so
     *    no manager with an activity as its context ever gets a listener, and its stub holds only
     *    the application; and onDestroy removes the old handler (releaseForKeptRecreation), so
     *    handlers do not pile up on that one shared manager. Reads, writes and the change
     *    notifications go through the same manager as before, for the same package and user.
     *  - the surface's accelerometer listener (SDLSurface.handleResume and the SDL thread's start):
     *    the SensorManager holds the old surface. Normally removed when SDL pauses, but a kept
     *    re-creation does not guarantee that pause reached the old surface. Fixed likewise.
     *  - not holders: HIDDeviceManager (onDestroy releases it on every path, refcounted, and the
     *    new onCreate acquires a new one); SDLAudioManager's static context and SDL.mContext,
     *    mSingleton, mSurface and the rest of SDLActivity's statics (the new onCreate overwrites
     *    them; the audio device callback has no outer instance and AudioManager keeps only the
     *    application context); the decor view's system UI listener (the old window's own);
     *    WidgetBoxNative's listeners (the host's re-attach removes them) and the App's activity
     *    reference (replaced at the re-bind). A game controller's sensor listeners
     *    (SDLControllerManager) are per device, not per activity, and are left as they are.
     */
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        final boolean kept = sRecreating;
        sRecreating = false;
        final int testReleaseCapMs = sTestReleaseCapMs;
        sTestReleaseCapMs = 0;  // the next onCreate's only, kept or not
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
            if (testReleaseCapMs > 0) {
                releaseAfterSdlResumedForTesting(this, testReleaseCapMs);
            } else {
                WidgetBoxNative.activityRecreated(this);
            }
            if (sTestRecreating && sTestRecreatesLeft == 0) {
                sTestRecreating = false;
                sTestAskedOf = null;
                Log.v(TAG, "test re-creations done");
            }
        }
        sHostParked = false;
        sPausePending = false;
        sResumedNoPause = false;
    }

    // Whether SDL will let the new activity keep this main: SDL 3.4.18's SDLActivity.onCreate ends
    // the process at a second onCreate unless SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY is set
    // (wb::App and sdl3::NativeLink set it). Without it nothing is parked: a host parked here would
    // only be killed there, so the re-creation goes as with SDL alone (its quit in onDestroy, then
    // the exit).
    private boolean sdlKeepsMain() {
        if (mBrokenLibraries) return false;
        try {
            return SDLActivity.nativeAllowRecreateActivity();
        } catch (UnsatisfiedLinkError e) {
            return false;
        }
    }

    private static RecreationLogic.Sdl sdlState() {
        if (mCurrentNativeState == NativeState.RESUMED) return RecreationLogic.Sdl.RESUMED;
        if (mCurrentNativeState == NativeState.PAUSED) return RecreationLogic.Sdl.PAUSED;
        return RecreationLogic.Sdl.INIT;
    }

    @Override
    protected void onResume() {
        super.onResume();
        // The next test re-creation (recreateForTesting), from the new activity.
        if (sTestRecreating && sTestRecreatesLeft > 0 && sTestAskedOf != this) {
            sTestAskedOf = this;
            if (sTestRecreateGapMs == 0) {
                recreateNextForTesting();
            } else {
                new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        recreateNextForTesting();
                    }
                }, sTestRecreateGapMs);
            }
        }
    }

    // ---- Test hook: re-creations on demand (debuggable builds only) ----
    // Configuration changes no longer re-create the activity (configChanges lists all but mcc, mnc
    // and resourcesUnused, and from targetSdk 26 Android never re-creates for mcc or mnc), so the smoke tests re-create it through Activity.recreate(): the smoke
    // app's --wb-smoke-recreate=<n>[,<gap ms>] (tests/mobile/smoke_app.cpp, through JNI) and the
    // intent extra wb_recreate=<n>[,<gap ms>] (tools/mobile/android_smoke.sh, onNewIntent). Each
    // next re-creation is asked from the new activity's onResume, <gap ms> later. With 0 it is
    // asked in onResume itself, right after onCreate released the host. Android carries out the
    // relaunch only after the new window's first traversal, so on the device (API 33 emulator)
    // SDL had already resumed the new activity by its onPause: this does not reach the path where
    // the host waits in SDL's pause. Not library API. UI thread only.
    private static boolean sTestRecreating;      // a sequence runs
    private static int sTestRecreatesLeft;       // re-creations still to ask for
    private static int sTestRecreateGapMs;
    private static Activity sTestAskedOf;        // the activity the last re-creation was asked of
    // wb_release_late_ms=<cap>: the (single) kept re-creation of the sequence releases the host
    // only once SDL has sent the new surface's resume (mCurrentNativeState RESUMED), which cancels
    // the pause queued for the host in SDL's queue: the order in which SDL sends no lifecycle event
    // for the re-creation. Polled every 10 ms on the UI thread, at most <cap> ms; then the host is
    // released anyway and the log says the order was not forced. Armed only when that re-creation
    // was asked (recreate() called), and cleared by the next onCreate, so it cannot reach a later
    // one; the held release is dropped if its activity is re-created again or destroyed first.
    private static int sTestReleaseCapMs;

    private static void releaseAfterSdlResumedForTesting(final Activity created, final int capMs) {
        final long start = android.os.SystemClock.uptimeMillis();
        final Handler handler = new Handler(Looper.getMainLooper());
        Log.v(TAG, "test: host release delayed until SDL resumed (cap " + capMs + " ms)");
        handler.post(new Runnable() {
            @Override
            public void run() {
                final long waited = android.os.SystemClock.uptimeMillis() - start;
                // Only for the activity it was armed for, while it lives: a further re-creation
                // during the hold released the host in its own onCreate, and a late release here
                // could free a park asked by a re-creation after that.
                if (mSingleton != created || created.isDestroyed()) {
                    Log.v(TAG, "test: held release superseded (the activity was re-created again)");
                    return;
                }
                if (mCurrentNativeState == NativeState.RESUMED) {
                    Log.v(TAG, "test: host released after SDL resumed (" + waited + " ms)");
                } else if (waited >= capMs) {
                    Log.w(TAG, "test: host release cap reached before SDL resumed (" + waited
                            + " ms): order not forced");
                } else {
                    handler.postDelayed(this, 10);
                    return;
                }
                WidgetBoxNative.activityRecreated(created);
            }
        });
    }

    private static boolean debuggable(Context c) {
        return (c.getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0;
    }

    // Starts a sequence of `count` re-creations, the first now (UI thread).
    // Starts a sequence of `count` re-creations, the first now (UI thread). Returns whether the
    // first was asked (recreate() called); if not, no sequence is left behind.
    private static boolean startTestRecreations(int count, int gapMs) {
        if (count <= 0) return false;
        sTestRecreating = true;
        sTestRecreatesLeft = count;
        sTestRecreateGapMs = Math.max(0, gapMs);
        Log.v(TAG, "test re-creations: " + count + ", " + sTestRecreateGapMs + " ms apart");
        if (recreateNextForTesting()) return true;
        Log.w(TAG, "test re-creations: none asked (no running activity)");
        sTestRecreating = false;
        sTestRecreatesLeft = 0;
        return false;
    }

    // Returns whether it called recreate().
    private static boolean recreateNextForTesting() {
        SDLActivity a = mSingleton;
        if (sTestRecreatesLeft <= 0 || a == null || a.isFinishing()) return false;
        --sTestRecreatesLeft;
        sTestAskedOf = a;  // the next one is asked from the new activity's onResume
        Log.v(TAG, "test re-creation asked (" + sTestRecreatesLeft + " more to come)");
        a.recreate();
        return true;
    }

    /**
     * Test hook (the smoke app, any thread): re-creates the activity `count` times, `gapMs` apart
     * (see above). Nothing in a release build.
     */
    static void recreateForTesting(final int count, final int gapMs) {
        final SDLActivity a = mSingleton;
        if (a == null || !debuggable(a)) return;
        new Handler(Looper.getMainLooper()).post(new Runnable() {
            @Override
            public void run() {
                startTestRecreations(count, gapMs);
            }
        });
    }

    // The intent extras of the smoke script (debuggable builds; am start to the running activity):
    // wb_recreate=<n>[,<gap ms>], a re-creation sequence starting now, with wb_release_late_ms=<cap>
    // (int; n must be 1) the host released only after SDL's resume, at most <cap> ms late; wb_gc (boolean), two full
    // garbage collections with finalization, then "test gc done", before the script counts the
    // live activities (dumpsys meminfo: a kept re-creation must not leave the old one alive).
    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent == null || !debuggable(this)) return;
        if (intent.getBooleanExtra("wb_gc", false)) {
            for (int i = 0; i < 2; ++i) {
                System.gc();
                System.runFinalization();
            }
            Log.v(TAG, "test gc done");
        }
        String spec = intent.getStringExtra("wb_recreate");
        if (spec == null) return;
        String[] parts = spec.trim().split(",");
        try {
            int count = Integer.parseInt(parts[0].trim());
            int gap = parts.length > 1 ? Integer.parseInt(parts[1].trim()) : 0;
            int cap = intent.getIntExtra("wb_release_late_ms", 0);
            if (cap > 0 && count != 1) {
                Log.w(TAG, "wb_release_late_ms: only with one re-creation (wb_recreate=1); ignored");
                cap = 0;
            }
            // Armed only when recreate() was called, so the kept re-creation it is for follows; it
            // is cleared as soon as that re-creation uses it. A sequence that did not start
            // leaves nothing armed for a later (natural) re-creation.
            sTestReleaseCapMs = startTestRecreations(count, gap) ? Math.max(0, cap) : 0;
        } catch (NumberFormatException e) {
            Log.w(TAG, "wb_recreate: not <n>[,<gap ms>]: " + spec);
        }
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
     * queues one counted pause for the released host. It assumes no RESUME waits in the queue.
     *  - A park that times out (the host did not reach poll() within 2.5 s) leaves it to
     *    onDestroy. From PAUSED, onPause's resume is not followed by any pause (onStop keeps
     *    PAUSED), so onDestroy sends no second resume (sResumedNoPause): nothing would take it, and
     *    onCreate's final pause would cancel it instead of queueing the released host's pause.
     *    From INIT, onStop's pause follows; when it cancels onPause's resume the host never paused,
     *    and onDestroy's resume can still be left over. That needs a timed-out park whose resume
     *    the host had not taken; the cost is frames to the old surface until SDL's resume.
     * The decisions are RecreationLogic's (modelled on the host by
     * tests/mobile/recreation/RecreationModelTest.java).
     */
    @Override
    protected void onPause() {
        if (isChangingConfigurations() && sdlKeepsMain()) {
            final RecreationLogic.Sdl sdl = sdlState();
            final boolean attached = WidgetBoxNative.attachedTo(this);
            final boolean resume = RecreationLogic.resumeInPause(sdl);
            sHostParked = WidgetBoxNative.recreationStarting(resume);
            final boolean resumeSent = resume && WidgetBoxNative.lastResumeSent();
            sPausePending = RecreationLogic.pausePending(sHostParked, sdl);
            sResumedNoPause = RecreationLogic.resumedWithNoPauseToCome(sHostParked, resumeSent, sdl);
            // "(resumed first)": SDL got a resume before the park (bug 2's path); "re-attach
            // pending": the native listeners are not this activity's yet (bug 1's path).
            Log.v(TAG, "re-creation starts in onPause; host parked: " + sHostParked
                    + (resumeSent ? " (resumed first)" : "") + "; SDL " + sdl
                    + (attached ? "" : "; re-attach pending"));
        }
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (isChangingConfigurations() && sdlKeepsMain() && !mSDLMainFinished && mSDLThread != null
                && mSDLThread.isAlive()) {
            if (!sHostParked) {
                // No park in onPause: the activity was already paused or stopped (HOME, a dialog,
                // multi-window), or the park timed out. The host may be blocked in SDL's pause on
                // the semaphore the new onCreate replaces: a resume wakes it (dropping a pause it
                // has not taken yet), and it parks before drawing.
                final RecreationLogic.Sdl sdl = sdlState();
                sHostParked = WidgetBoxNative.recreationStarting(
                        RecreationLogic.resumeInDestroy(sdl, sResumedNoPause));
                sPausePending = false;
                Log.v(TAG, "re-creation starts in onDestroy; host parked: " + sHostParked + "; SDL " + sdl
                        + (sResumedNoPause ? " (resumed in onPause)" : ""));
            }
            if (sHostParked) {
                releaseForKeptRecreation();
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

    // The clipboard is the application's (see the comment above onCreate): SDLClipboardHandler
    // gets its manager from SDL.getContext(), this activity, and an activity's own manager would
    // tie the activity to the binder stub the manager registers with system_server. Before
    // attachBaseContext there is no application context: the activity's own answer then.
    @Override
    public Object getSystemService(String name) {
        if (Context.CLIPBOARD_SERVICE.equals(name) && getBaseContext() != null) {
            Context app = getApplicationContext();
            if (app != null) return app.getSystemService(name);
        }
        return super.getSystemService(name);
    }

    // A kept re-creation's onDestroy: removes what SDL registered for this activity and would
    // otherwise keep alive (see the comment above onCreate). SDLClipboardHandler is package-private
    // in org.libsdl.app, so its listener is reached through the public interface it implements; it
    // was added to the application's ClipboardManager (getSystemService above), the same instance
    // getSystemService returns here. The host is parked: SDL's thread calls no clipboard
    // method meanwhile, and the new onCreate makes its own handler.
    private void releaseForKeptRecreation() {
        Object handler = mClipboardHandler;
        if (handler instanceof ClipboardManager.OnPrimaryClipChangedListener) {
            ClipboardManager clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (clipboard != null)
                clipboard.removePrimaryClipChangedListener((ClipboardManager.OnPrimaryClipChangedListener) handler);
        }
        WidgetBoxSurface surface = widgetBoxSurface();
        if (surface != null) surface.releaseSensors();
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
