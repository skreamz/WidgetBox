package org.widgetbox.app;

import android.app.Activity;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.res.Configuration;
import android.database.ContentObserver;
import android.graphics.Point;
import android.graphics.Rect;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowInsets;
import android.view.WindowInsetsAnimation;
import android.view.accessibility.AccessibilityManager;

import org.libsdl.app.SDLActivity;

import java.util.List;

/**
 * The Java side of widgetbox::native on Android (src/native/android.cpp). It reports the on-screen
 * keyboard (its height, the display's bottom edge and the SDL view's top on the screen, from which
 * the native side places it in the window), the font scale and whether animations are off, through
 * natives that android.cpp registers (RegisterNatives) when it attaches a window.
 *
 * The native side calls start, stop and settingsChanged from its own thread; each hops to the UI
 * thread (runOnUiThread), where every listener runs and every native is called. nativePtr is a
 * handle to native state: after stop the natives are never called with it again, and its release
 * hands it back.
 *
 * - The keyboard, read when the SDL surface's parent view lays out (an OnGlobalLayoutListener: the
 *   manifest's adjustResize shrinks a window that is not edge to edge, which relays it out) and,
 *   on API 30+, at the end of each keyboard inset animation (a WindowInsetsAnimation.Callback on
 *   that view, for an edge-to-edge window, which adjustResize does not shrink; SDL's own
 *   OnApplyWindowInsetsListener on the surface stays). The height is the root insets' ime() bottom
 *   on API 30+, and on API 26-29 the display's height below the window's visible display frame
 *   (under 15% of the display, a navigation bar, counts as no keyboard). Reported on change only.
 * - The settings: the font scale and the display's density (densityDpi / 160, as SDLSurface
 *   computes the density it gives SDL once) are the configuration's (re-read on settingsChanged,
 *   which WidgetBoxActivity.onConfigurationChanged calls: configChanges lists density, so a
 *   display-size change arrives there); reduced motion is animator_duration_scale 0, observed
 *   with a ContentObserver.
 * - Re-creation: WidgetBoxActivity calls recreationStarting before an activity is re-created and
 *   activityRecreated(activity) when the new one was created and SDL's main kept running;
 *   onActivity wakes the native host, whose re-attach (stop, then start with the new activity)
 *   moves every listener to it. The park natives take no nativePtr: their state is the process's
 *   (src/native/android_park.hpp), so a re-creation that comes while a re-attach's stop and start
 *   are still queued on the UI thread (sPtr 0 or a stopped handle) still parks the host.
 * - Haptics: haptic(constant) performs a HapticFeedbackConstants value on the SDL surface's view
 *   (SDLActivity.getContentView()), with no flags; a debuggable build logs
 *   "haptic <constant> -> <result>" under the tag WidgetBoxNative.
 * - Accessibility (Layer 4e): the screen reader state is AccessibilityManager.isEnabled() (true for
 *   any enabled accessibility service, UiAutomation too), reported through onA11yState at start
 *   and from an accessibility state listener and a touch exploration state listener, which stop
 *   removes (an activity re-creation moves them to the new activity). The surface's node provider
 *   (WidgetBoxAccessibility) reads the native snapshot through the a11y natives with a11yPtr();
 *   a11yEvents, called by the native host thread after each accessibility flush, hops to the UI
 *   thread and hands the events to the current surface's provider.
 */
public final class WidgetBoxNative {
    private WidgetBoxNative() {}

    // UI thread only, except sActivity, which start sets so that stop can post to the UI thread.
    private static volatile Activity sActivity;
    private static long sPtr;  // 0: stopped
    // The natives are registered (the native side's first start; they stay registered for the
    // process). Before that, the park natives must not be called.
    private static volatile boolean sNativesRegistered;
    private static View sView;
    private static Object sImeCallback;  // the API 30+ WindowInsetsAnimation.Callback
    private static ViewTreeObserver.OnGlobalLayoutListener sLayoutListener;
    private static ContentObserver sAnimatorObserver;
    private static String sLastIme;  // the last report, to send only changes
    private static AccessibilityManager sA11yManager;
    private static AccessibilityManager.AccessibilityStateChangeListener sA11yStateListener;
    private static AccessibilityManager.TouchExplorationStateChangeListener sTouchExplorationListener;

    // The keyboard's height (0: hidden), the display's bottom edge and the view's top on the
    // screen, in pixels.
    static native void onIme(long ptr, int imeHeightPx, int screenBottomPx, int viewTopOnScreenPx);
    // The font scale, whether animations are off, and the display's density (densityDpi / 160).
    static native void onSettings(long ptr, float fontScale, boolean reducedMotion, float density);
    // The activity is about to be re-created: asks the host thread to park at its next poll()
    // (false: no host attached in the process), then waits until it is parked (true) or a timeout.
    static native boolean requestPark();
    static native boolean awaitPark();
    // The activity was re-created and this main kept running (WidgetBoxActivity.onCreate): posts
    // the activity change and releases the parked host.
    static native void onActivity(Activity a);
    // Hands nativePtr back: called once, after stop removed everything.
    static native void release(long ptr);

    // Accessibility (src/native/android.cpp; UI thread, with a11yPtr()): reads of the latest
    // published snapshot of the window (null, or -1 for an id, when it has no such node or none is
    // published yet), the action a screen reader asks for (true: the node lists it; the host runs
    // it at its next poll), and the screen reader state.
    static native int[] a11yNode(long ptr, int virtualId);
    static native String[] a11yText(long ptr, int virtualId);
    static native String a11yActionLabel(long ptr, int action);
    static native int[] a11yChildren(long ptr, int virtualId);
    static native float[] a11yRange(long ptr, int virtualId);
    static native int a11yHit(long ptr, int xPx, int yPx);
    static native int a11yFocus(long ptr);
    static native boolean a11yAction(long ptr, int virtualId, int action, String text, int start, int end);
    static native void onA11yState(long ptr, boolean enabled);

    /** The handle the a11y natives take (UI thread): 0 before start and after stop. */
    static long a11yPtr() {
        return sPtr;
    }

    /**
     * One accessibility flush's events (the native host thread): hops to the UI thread, where the
     * current surface's provider sends them (WidgetBoxAccessibility.onEvents). Never waits.
     */
    static void a11yEvents(final int[] kinds, final int[] ids, final String[] texts) {
        final Activity a = sActivity;
        if (a == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (sPtr == 0) return;
                WidgetBoxSurface s = WidgetBoxActivity.widgetBoxSurface();
                if (s != null && s.accessibility() != null) s.accessibility().onEvents(kinds, ids, texts);
            }
        });
    }

    /** Installs the listeners for the activity's SDL view and reports the current values. */
    static void start(final Activity a, final long nativePtr) {
        sNativesRegistered = true;  // the native side registered them before this call
        sActivity = a;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                stopOnUiThread();
                sActivity = a;
                sPtr = nativePtr;
                install(a);
                reportSettings();
                reportIme();
                reportA11y();
            }
        });
    }

    /** Removes everything start installed; the natives are not called with its pointer again. */
    static void stop() {
        final Activity a = sActivity;
        if (a == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                stopOnUiThread();
            }
        });
    }

    /** Re-reads the settings and reports them (a configuration change, a refresh). */
    static void settingsChanged() {
        final Activity a = sActivity;
        if (a == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                reportSettings();
            }
        });
    }

    /**
     * WidgetBoxActivity.onPause or onDestroy of an activity about to be re-created (UI thread):
     * waits (bounded) until the native host has parked outside SDL's event pump. With resumeSdl
     * it first sends SDL a resume, after the park was requested, so a host blocked in SDL's pause
     * wakes and parks before it draws. Returns whether it parked (false also when nothing is
     * attached).
     */
    static boolean recreationStarting(boolean resumeSdl) {
        sLastResumeSent = false;
        if (!sNativesRegistered || !requestPark()) return false;
        if (resumeSdl) {
            SDLActivity.nativeResume();
            sLastResumeSent = true;
        }
        return awaitPark();
    }

    // UI thread: whether the last recreationStarting sent SDL its resume (the park was requested).
    private static boolean sLastResumeSent;

    static boolean lastResumeSent() {
        return sLastResumeSent;
    }

    /** UI thread: the listeners are installed for this activity (its host's re-attach reached Java). */
    static boolean attachedTo(Activity a) {
        return sPtr != 0 && sActivity == a;
    }

    /**
     * WidgetBoxActivity.onCreate of a re-created activity (UI thread), after SDL's: the native side
     * wakes its host, which re-attaches with the new activity (stop, then start with it).
     */
    static void activityRecreated(Activity a) {
        if (sNativesRegistered) onActivity(a);
    }

    /** Performs a HapticFeedbackConstants value on the SDL surface's view, on the UI thread. */
    static void haptic(final int constant) {
        final Activity a = sActivity;
        if (a == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                View v = SDLActivity.getContentView();
                if (v == null) return;
                boolean performed = v.performHapticFeedback(constant);
                if ((a.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0)
                    Log.d("WidgetBoxNative", "haptic " + constant + " -> " + performed);
            }
        });
    }

    /**
     * App.setOrientation (the native host thread): the activity's requested orientation, an
     * ActivityInfo.SCREEN_ORIENTATION_* value, set on the UI thread. WidgetBoxActivity ignores what
     * SDL asks for from here on. After a re-creation the host calls it again for the new activity.
     */
    static void setOrientation(final int requested) {
        WidgetBoxActivity.keepOrientation();
        final Activity a = sActivity;
        if (a == null) return;
        a.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                a.setRequestedOrientation(requested);
            }
        });
    }

    // The view the SDL surface sits in (SDLActivity's layout, the content view's child).
    private static View sdlParent(Activity a) {
        View content = a.findViewById(android.R.id.content);
        if (content instanceof ViewGroup && ((ViewGroup) content).getChildCount() > 0)
            return ((ViewGroup) content).getChildAt(0);
        return content;
    }

    private static void install(Activity a) {
        sView = sdlParent(a);
        if (sView != null) {
            if (Build.VERSION.SDK_INT >= 30) sImeCallback = Api30.install(sView);
            sLayoutListener = new ViewTreeObserver.OnGlobalLayoutListener() {
                @Override
                public void onGlobalLayout() {
                    reportIme();
                }
            };
            sView.getViewTreeObserver().addOnGlobalLayoutListener(sLayoutListener);
        }
        sAnimatorObserver = new ContentObserver(new Handler(Looper.getMainLooper())) {
            @Override
            public void onChange(boolean selfChange) {
                reportSettings();
            }
        };
        a.getContentResolver().registerContentObserver(
                Settings.Global.getUriFor(Settings.Global.ANIMATOR_DURATION_SCALE), false, sAnimatorObserver);
        sA11yManager = (AccessibilityManager) a.getSystemService(Context.ACCESSIBILITY_SERVICE);
        if (sA11yManager != null) {
            sA11yStateListener = new AccessibilityManager.AccessibilityStateChangeListener() {
                @Override
                public void onAccessibilityStateChanged(boolean enabled) {
                    reportA11y();
                }
            };
            sTouchExplorationListener = new AccessibilityManager.TouchExplorationStateChangeListener() {
                @Override
                public void onTouchExplorationStateChanged(boolean enabled) {
                    reportA11y();
                }
            };
            sA11yManager.addAccessibilityStateChangeListener(sA11yStateListener);
            sA11yManager.addTouchExplorationStateChangeListener(sTouchExplorationListener);
        }
    }

    // Reports whether any accessibility service is enabled (the native side drops repeats).
    private static void reportA11y() {
        if (sPtr == 0 || sA11yManager == null) return;
        onA11yState(sPtr, sA11yManager.isEnabled());
    }

    private static void stopOnUiThread() {
        Activity a = sActivity;
        if (sView != null) {
            if (sImeCallback != null) Api30.uninstall(sView);
            if (sLayoutListener != null) sView.getViewTreeObserver().removeOnGlobalLayoutListener(sLayoutListener);
        }
        if (sAnimatorObserver != null && a != null) a.getContentResolver().unregisterContentObserver(sAnimatorObserver);
        if (sA11yManager != null) {
            if (sA11yStateListener != null) sA11yManager.removeAccessibilityStateChangeListener(sA11yStateListener);
            if (sTouchExplorationListener != null)
                sA11yManager.removeTouchExplorationStateChangeListener(sTouchExplorationListener);
        }
        sA11yManager = null;
        sA11yStateListener = null;
        sTouchExplorationListener = null;
        sView = null;
        sImeCallback = null;
        sLayoutListener = null;
        sAnimatorObserver = null;
        sLastIme = null;
        long ptr = sPtr;
        sPtr = 0;
        if (ptr != 0) release(ptr);
    }

    private static void reportSettings() {
        Activity a = sActivity;
        if (sPtr == 0 || a == null) return;
        float fontScale = a.getResources().getConfiguration().fontScale;
        float animatorScale = Settings.Global.getFloat(a.getContentResolver(),
                Settings.Global.ANIMATOR_DURATION_SCALE, 1.0f);
        onSettings(sPtr, fontScale, animatorScale == 0.0f, density(a));
    }

    // The display's density as SDL computes it (densityDpi / 160), from the configuration, which
    // onConfigurationChanged already carries the new value in; the display's real metrics when the
    // configuration has none.
    @SuppressWarnings("deprecation")
    private static float density(Activity a) {
        int dpi = a.getResources().getConfiguration().densityDpi;
        if (dpi == Configuration.DENSITY_DPI_UNDEFINED) {
            DisplayMetrics m = new DisplayMetrics();
            a.getWindowManager().getDefaultDisplay().getRealMetrics(m);
            dpi = m.densityDpi;
        }
        return dpi > 0 ? dpi / 160.0f : 0.0f;
    }

    // Reports the keyboard when anything of it changed.
    private static void reportIme() {
        Activity a = sActivity;
        if (sPtr == 0 || sView == null || a == null) return;
        int screenBottom = Build.VERSION.SDK_INT >= 30 ? Api30.screenBottom(a) : legacyScreenBottom(a);
        int ime = Build.VERSION.SDK_INT >= 30 ? Api30.imeHeight(sView) : legacyImeHeight(sView, screenBottom);
        int[] at = new int[2];
        sView.getLocationOnScreen(at);
        String key = ime + "," + screenBottom + "," + at[1];
        if (key.equals(sLastIme)) return;
        sLastIme = key;
        onIme(sPtr, ime, screenBottom, at[1]);
    }

    @SuppressWarnings("deprecation")
    // The display's bottom edge on the screen: its real height (the display starts at 0).
    private static int legacyScreenBottom(Activity a) {
        Point size = new Point();
        a.getWindowManager().getDefaultDisplay().getRealSize(size);
        return size.y;
    }

    // API 26-29: the display below the window's visible display frame; under 15% of the display (a
    // navigation bar) is no keyboard.
    private static int legacyImeHeight(View v, int screenBottom) {
        Rect frame = new Rect();
        v.getWindowVisibleDisplayFrame(frame);
        int below = screenBottom - frame.bottom;
        return below > screenBottom * 15 / 100 ? below : 0;
    }

    // API 30+ code, in a class of its own so older devices never load it.
    private static final class Api30 {
        static Object install(final View v) {
            WindowInsetsAnimation.Callback cb =
                    new WindowInsetsAnimation.Callback(WindowInsetsAnimation.Callback.DISPATCH_MODE_CONTINUE_ON_SUBTREE) {
                @Override
                public WindowInsets onProgress(WindowInsets insets, List<WindowInsetsAnimation> running) {
                    return insets;
                }

                @Override
                public void onEnd(WindowInsetsAnimation animation) {
                    if ((animation.getTypeMask() & WindowInsets.Type.ime()) == 0) return;
                    reportIme();
                    // The root insets may settle after the animation's end: read them once more
                    // after the next layout.
                    v.post(new Runnable() {
                        @Override
                        public void run() {
                            reportIme();
                        }
                    });
                }
            };
            v.setWindowInsetsAnimationCallback(cb);
            return cb;
        }

        static void uninstall(View v) {
            v.setWindowInsetsAnimationCallback(null);
        }

        static int imeHeight(View v) {
            WindowInsets insets = v.getRootWindowInsets();
            return insets == null ? 0 : insets.getInsets(WindowInsets.Type.ime()).bottom;
        }

        // The bottom edge of the window's bounds (the whole display for a full-screen task; the
        // task's area in split screen or freeform), in the coordinates of getLocationOnScreen.
        static int screenBottom(Activity a) {
            return a.getWindowManager().getCurrentWindowMetrics().getBounds().bottom;
        }
    }
}
