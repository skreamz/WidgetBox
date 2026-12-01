package org.widgetbox.app;

import android.content.res.Configuration;

import org.libsdl.app.SDLActivity;

/**
 * The activity of every WidgetBox Android app. SDL links statically into the app's single shared
 * library (wb_add_app), named by the Gradle resource wb_main_library. In a debug build only, the
 * intent extra wb_args (whitespace-separated) becomes main's argv after the program name (the
 * smoke script passes flags this way). The activity is exported (it is the launcher activity), so
 * any app could start it with extras: a release build ignores wb_args, and main gets no arguments.
 */
public class WidgetBoxActivity extends SDLActivity {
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
