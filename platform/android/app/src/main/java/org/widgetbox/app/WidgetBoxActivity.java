package org.widgetbox.app;

import org.libsdl.app.SDLActivity;

/**
 * The activity of every WidgetBox Android app. SDL links statically into the app's single shared
 * library (wb_add_app), named by the Gradle resource wb_main_library. The intent extra wb_args
 * (whitespace-separated) becomes main's argv after the program name.
 */
public class WidgetBoxActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { getString(R.string.wb_main_library) };
    }

    @Override
    protected String[] getArguments() {
        String args = getIntent() != null ? getIntent().getStringExtra("wb_args") : null;
        if (args == null || args.trim().isEmpty()) return new String[0];
        return args.trim().split("\\s+");
    }
}
