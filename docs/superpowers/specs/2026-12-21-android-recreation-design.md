# Android activity re-creation: fewer re-creations, and surviving two in a row (design)

**Status:** for approval. **Source:** a report from a downstream app's session (Blindsided), checked
against main at 144f8337.

## Why

On Android a configuration change the manifest's `configChanges` does not list re-creates the
activity. WidgetBox keeps the app alive through one re-creation, but:

- The generated manifest leaves out changes it could list: theme colours from the wallpaper and any
  resource overlay (`assetsPaths`), display size or a fold (`density`), `touchscreen` and
  `colorMode`. A freshly booted emulator re-creates every app about 25 s after boot for the
  wallpaper colours.
- Two re-creations close together end the app. API 37 sends two within 0.1–0.3 s for one density
  or overlay change. Two bugs cause this:
  1. **Re-attach gap (confirmed in the code).** After a re-creation the host re-attaches.
     `AndroidSource::attach` calls `stop()`, which marks the old `Block` dead at once. Java switches
     `sPtr` to the new Block later, in a runnable on the UI thread. An `onPause` in between calls
     `requestPark` on the dead Block, gets false, and the second re-creation ends the app. This hits
     `wb::App`, which re-attaches at once, and embedded hosts.
  2. **Host stuck in SDL's pause (reported; to be reproduced).** When the second re-creation comes
     before the new activity got its surface, the host is blocked in SDL's pause. `onPause` waits
     2.5 s for a park that can't happen, SDL's `onPause` then queues a pause, and `onDestroy`'s
     `nativeResume()` cancels that queued pause instead of waking the host. The app ends.
- `docs/guides/mobile.md` says a SIM change re-creates the activity. From targetSdk 26 Android
  handles `mcc`/`mnc` itself.

## Goals

- The listed changes re-lay out the running activity, with no re-creation.
- Any number of re-creations, however close together, keep the app running, in `wb::App` and in
  embedded hosts that follow the documented steps.
- After a density change the UI scale and touch sizes follow the new density, with no restart.
  Today they stay stale until the next launch, because SDL 3.4.18 sets a display's content scale
  only at startup.
- Apps can list more changes themselves.

## Non-goals

- Changing SDL. The fixes stay in WidgetBox's Java, native module and App.
- iOS, which has no activity re-creation.

## Approaches considered (for bug 1)

1. **Park state per process (chosen).** There is one SDL main and one host thread per process, so
   the park request and its state move from the per-attach `Block` into the process-wide `Shared`.
   Java parks through a handle that a re-attach never invalidates. Simple, and it removes the
   dead interval entirely.
2. **Swap the pointers in one UI-thread step.** The old Block stays parkable until Java's runnable
   switches to the new one. It closes the gap, but keeps two Blocks' park states in step across
   threads, which is harder to get right.
3. **Delay the re-attach** (what the downstream app does as a stopgap). It only moves the gap.

For bug 2: in `onPause`, when the host may be inside SDL's pause (the new activity hasn't been
resumed since the last re-creation), send the resume first, as `onDestroy` already does. Turning
off `SDL_HINT_ANDROID_BLOCK_ON_PAUSE` would also avoid it, but then the loop runs about every 100 ms
while the app is away, which costs battery. I chose not to.

## Design

1. **Manifest:** add `density|touchscreen|colorMode|assetsPaths` to the template's `configChanges`.
   `assetsPaths` needs compileSdk 36, which the generated project already uses. Older devices ignore
   it.
2. **`wb_add_app(... ANDROID_CONFIG_CHANGES <names>...)`:** appended to the template's list.
   Unknown names fail at configure time.
3. **Density follows the display:** the native module reports the display's density on a
   configuration change, as it already reports the font scale. The App applies it as the window's
   scale factor, so layout, text and touch sizes change at once. Embedded hosts get it through the
   same `native::Platform` report.
4. **Bug 1:** park state per process, as above. `requestPark` and `awaitPark` work across a
   re-attach. Listeners and accessibility still follow the Block, so nothing is posted to a
   detached window.
5. **Bug 2:** resume first in `onPause` when the host may be inside SDL's pause.
6. **Docs:** mobile.md: what is listed, what still re-creates, `ANDROID_CONFIG_CHANGES`, density
   following the display, the SIM line removed. Release notes.

## Testing

- Unit tests where the logic is host-side: the park state across a re-attach, the
  `ANDROID_CONFIG_CHANGES` validation, the density report becoming a scale factor.
- Android smoke on the project's own emulator:
  - Density and an overlay no longer re-create; the scale follows a `wm density` change.
  - Re-creation is still tested through a test hook in the smoke app that calls
    `Activity.recreate()`, because `wm density` no longer re-creates.
  - Two re-creations back to back, and one while the activity has no surface yet.
  - The re-creation steps run in the default steps, not only the extended ones, so CI covers them.

## Left to the builder

- How exactly the density reaches the App: a field in the settings report or a report of its own.
- How `onPause` tells that the host may be inside SDL's pause.
- Whether Blindsided's API 37 double re-creation can be reproduced on the project's emulator image,
  or only through the test hook.
