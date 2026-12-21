package org.widgetbox.app;

import android.content.Context;
import android.view.MotionEvent;
import android.view.accessibility.AccessibilityNodeProvider;

import org.libsdl.app.SDLSurface;

/**
 * The SDL surface of every WidgetBox Android app (WidgetBoxActivity.createSDLSurface, SDL's own
 * hook: SDL's sources are not patched). It adds accessibility (Layer 4e): its node provider
 * (WidgetBoxAccessibility) exposes the widgets as virtual views once the native side has started
 * (WidgetBoxNative), and while touch exploration is on a finger's hover is hit tested against them.
 * Everything else is SDLSurface's. An activity re-creation builds a new one, which works at once:
 * the provider reads the native side's current state at each call.
 */
public class WidgetBoxSurface extends SDLSurface {
    // Null only while SDLSurface's constructor runs.
    private WidgetBoxAccessibility mAccessibility;

    protected WidgetBoxSurface(Context context) {
        super(context);
        mAccessibility = new WidgetBoxAccessibility(this);
    }

    WidgetBoxAccessibility accessibility() {
        return mAccessibility;
    }

    /**
     * A kept activity re-creation (WidgetBoxActivity.onDestroy): drops every sensor listener this
     * surface registered (SDL's accelerometer, from handleResume and the SDL thread's start). The
     * SensorManager would otherwise hold the surface, and through it the destroyed activity.
     * Unregistering a listener that is not registered does nothing.
     */
    void releaseSensors() {
        if (mSensorManager != null) mSensorManager.unregisterListener(this);
    }

    /** The provider once the native side has started (WidgetBoxNative.start), null before. */
    @Override
    public AccessibilityNodeProvider getAccessibilityNodeProvider() {
        if (mAccessibility == null || WidgetBoxNative.a11yPtr() == 0) return super.getAccessibilityNodeProvider();
        return mAccessibility;
    }

    @Override
    public boolean dispatchHoverEvent(MotionEvent event) {
        if (mAccessibility != null && mAccessibility.dispatchHoverEvent(event)) return true;
        return super.dispatchHoverEvent(event);
    }
}
