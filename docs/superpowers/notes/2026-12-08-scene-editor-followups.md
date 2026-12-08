# Scene editor example: follow-ups

Minor findings from the reviews of the scene editor example (branch fix-view-scrollbars, 2026-12-08), left for the v1.0 backlog triage. None loses data.

- (task 3) tiny nodes (<3x handle) can't be body-dragged — handles cover them
- (task 3) click on selected node in multi-selection doesn't narrow selection on release
- (task 3) handles tested at one view scale only
- (task 4) SkinArt resolver captures this; copy/move not deleted
- (task 4) header doesn't say ~Context destroys the textures
- (task 4) disabled only styled for Button; caret/placeholder unset
- (task 4) skin test "differs from dark" weak; Image missing from loop
- (task 4) contrast test assumes theme texture rects order; shine now subtle (0x18)
- (task 5) multi-selection Name editable → all same name
- (task 5) Editor::console_ mirror unbounded
- (task 5) skin warnings are logged again on every re-parse
- (task 5) save not atomic, no error reason
- (task 5) hierarchy syncing_ reset not restored
- (task 5) tree selection id order not click order
- (task 5) scenes bypass injected FileSystem
- (task 5) tour bypasses Inspector typing and Open dialog
- Fix-wave residue: include/widgetbox/context.hpp Window::requestClose and setCloseHandler docs do not mention that wb::App now runs the main window's close handler; a main-window handler must keep the window or call quit().
- Fix-wave residue: the editor's and the Skin panel's confirm dialogs have separate guards, so both can be open at once.
- Fix-wave residue: if showMessage cannot open (hidden overlay, teardown) it never calls done, so the editor's asking_ guard stays set.
- Fix-wave residue: --tour <folder> reads argv narrow (ANSI on Windows).
