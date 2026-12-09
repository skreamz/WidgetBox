# API review: platform slice (app, sdl3, vulkan, native, code/*, CMake consumer API)

BREAK-NOW: 7 (2 of them are CMake default decisions)
ADDITIVE-LATER: 9
DOC: 3 (+ 1 release-checklist item under Other)

---

## BREAK-NOW

### B1. `App::onBack` / `App::onLifecycle` use the `onX` name for replace-semantics setters, and onBack's handler cannot learn which window
- `include/widgetbox/app.hpp:221` `void onBack(std::function<bool()> handler);`
- `include/widgetbox/app.hpp:228` `void onLifecycle(std::function<void(Lifecycle)> handler);`
- **Conflict:** across the library, `onX(fn)` connects to a Signal (it adds a handler) and returns `Derived&`. Examples: `Menu::onClosed` menu.hpp:209, `Popup::onClosed` popup.hpp:158, `TabBar::onCloseRequested` tab_bar.hpp:165, `CodeEditor::onDefinitionRequested` code_editor.hpp:317, `LspClient::onStateChanged` lsp_client.hpp:133. The one-handler, replace-it pattern is named `setXHandler`: `Window::setCloseHandler` context.hpp:236. These two App methods *replace* the handler (null removes it) but use the `on` prefix. A user who calls `app.onLifecycle(saveState)` and later `app.onLifecycle(pauseAudio)` silently loses the first handler. Code written against Button's onClick will expect both to run.
- **Growth:** app.hpp:129-136 says the App calls the Back handler for a Back on the main window *and on every detached window*, but `std::function<bool()>` cannot say which window it came from. Adding that parameter later is the loadFont problem.
- **Proposal:** `App& setBackHandler(std::function<bool(Window&)>)` and `App& setLifecycleHandler(std::function<void(Lifecycle)>)`. As an alternative for lifecycle, `Signal<Lifecycle> lifecycleChanged` plus `onLifecycleChanged` connector, which lets several subsystems listen. Keep the bool-returning Back as a handler: it is a decision, not a notification.
- **Cost:** about 20 sites (src 3, tests 13, docs/guides 4).

### B2. `sdl3::Platform` configures itself through public data members
- `include/widgetbox/sdl3.hpp:599` `std::atomic<bool> manageLifecycle{true};`
- `sdl3.hpp:603-604` `std::function<void(WindowId, SDL_Window*)> onWindowCreated, onWindowDestroying; std::function<void(WindowId)> onCloseRequested;`
- `sdl3.hpp:609` `bool createHidden = false;`
- **Conflict:** this is the only backend class configured through raw fields. Its siblings use accessors: `sdl3::Renderer::setPaused/paused` sdl3.hpp:326 (also atomic underneath), `native::Platform::setWake` native.hpp:168, `vulkan::Presenter::setPaused` vulkan.hpp:583, and `App::onX` above. Exposing `std::atomic<bool>` makes the storage type part of the API. The `std::function` fields lock in their signatures: `onWindowCreated` cannot later gain a `WindowKind` or `const WindowDesc&` (Preview windows are already special-cased in createWindow, sdl3.hpp:632), and assigning a field cannot be observed. `onCloseRequested` also reuses the name of TabBar's connector method (tab_bar.hpp:165) for a different kind of thing.
- **Proposal:** `setManageLifecycle(bool)/manageLifecycle()`, `setCreateHidden(bool)/createHidden()`, and `setWindowCallbacks(...)` or `setWindowCreatedHandler / setWindowDestroyingHandler / setCloseRequestHandler`, following the `setXHandler` naming in B1. Accessors, not fields.
- **Cost:** about 69 lines (src/sdl3 18, examples 12 (embedded, game_ui hosts, vulkan_embedded), tests 29, docs/guides/embedding-sdl3.md 10). It is mechanical.

### B3. Test-only inject hooks are public members of both renderers, the Device and the Presenter
- `sdl3.hpp:349` `injectFrameFailures`, `:352` `injectRecreateFailure`, `:390` `injectLayerExtentLimit`, `:394` `injectEffectPassFailures`, `:398` `injectPipelineFailures`
- `vulkan.hpp:381` `Renderer::injectRecreateFailure`, `:385` `injectLayerExtentLimit`, `:486` `Device::injectDeviceLost`, `:627-628` `Presenter::injectOutOfDate/injectSuboptimal`
- **Conflict:** the library already has the right home for these. `vulkan::Renderer`, `Presenter` and `native::Platform` friend `detail::RendererAccess` / `PresenterAccess` / `PlatformAccess` (vulkan.hpp:389, 632; native.hpp:172), and `App` friends `detail::AppAccess` (app.hpp:293), so tests reach internals without public API. Every later backend rewrite would have to keep implementing `injectPipelineFailures(n, after)` and the others forever.
- **Proposal:** move them to the existing `detail::*Access` friends. sdl3::Renderer would need a new `detail::RendererAccess`. If they must stay for host fault testing (docs/guides/vulkan.md:209 mentions the vulkan ones), document them as unstable or move them to a `testing` sub-namespace.
- **Cost:** about 70 lines (mostly tests and the definitions in src). There are no example uses. Low priority, but the pattern is cheap to fix now.

### B4. External-texture method names differ between the two renderers
- `sdl3.hpp:317` `void setExternalTexture(TextureId, SDL_GPUTexture*)`, `:322` `bool hasExternalTexture(TextureId) const`
- `vulkan.hpp:294` `void setExternal(TextureId, VkImageView, VkImageLayout)`, `:296` `bool hasExternal(TextureId) const`
- **Conflict:** the two renderers implement the same concept (both have `registerExternal`, sdl3.hpp:313 and vulkan.hpp:289), and Context names it `createExternalTexture` / `destroyTexture`. Vulkan's short names are the odd ones out.
- **Proposal:** rename the vulkan methods to `setExternalTexture` / `hasExternalTexture`. After 1.0 the only fix is a permanent deprecated alias.
- **Cost:** about 52 lines (vulkan src 12, tests 37, examples 2, docs/guides 12). Medium value. Skip it if the controller is trimming churn.

### B5. `LspClient::messageShown` / `logged` pass LSP's MessageType as a bare `int`
- `include/widgetbox/code/lsp_client.hpp:130` `Signal<int, std::string_view> messageShown;`, `:132` `Signal<int, std::string_view> logged;`, `:134-135` the matching `onX(std::function<void(int, std::string_view)>)`
- **Conflict:** the same module types LSP's numbered severities as an enum: `code::Severity` language_service.hpp:30, "LSP's severities (and numbering)", and `CompletionKind` :42. vulkan has `MessageSeverity` vulkan.hpp:396. Changing `int` to an enum class later breaks every connected `[](int, std::string_view)` handler, because an enum class does not convert to int.
- **Proposal:** `enum class LspMessageType : std::uint8_t { Error = 1, Warning, Info, Log };` used by both signals.
- **Cost:** 6 lines (src 3, tests 2, docs 1). Cheap.

### B6. `wb_add_app` on Windows builds a console-subsystem executable, and this is undecided and undocumented
- `cmake/WidgetBoxApp.cmake:394` `add_executable(${target} ${_wb_SOURCES})`. No `WIN32_EXECUTABLE` and no keyword for it. A grep for WIN32_EXECUTABLE/subsystem/console in docs/guides, README and cmake finds nothing.
- **Why now:** every desktop Windows app built with wb_add_app opens a console window next to its GUI. Flipping the default after 1.0 changes the behaviour of shipped consumer builds: stdout logging disappears, and an app that does not include `<widgetbox/main.hpp>` would lose its entry point (WinMain), although the contract at WidgetBoxApp.cmake:5 says it must include it.
- **Proposal:** decide now. Either (a) default `WIN32_EXECUTABLE ON` with a `CONSOLE` keyword to opt out, or (b) keep the console default, add a `WINDOWED` keyword, and document the choice in packaging.md.
- **Cost:** one property plus a keyword in WidgetBoxApp.cmake. There are about 5 in-repo wb_add_app calls (examples/CMakeLists.txt, tests/mobile, tests/packaging, tests/consumer_install).

### B7. The default `BUNDLE_ID` puts every consumer app under `org.widgetbox.<target>`
- `cmake/WidgetBoxApp.cmake:41-44, 168-177, 242-244`. Documented in docs/guides/packaging.md:30.
- **Why now:** Android package names and iOS bundle ids are global store identities. Two unrelated developers who each ship a target called `game` both get `org.widgetbox.game`, and the second one cannot upload. An app is also published under the WidgetBox project's reverse domain. Once apps ship, changing the default re-identifies them, because an update with a new id is a new app. That makes the default impossible to change after 1.0. Making BUNDLE_ID required later breaks builds.
- **Proposal (cheap):** keep the default for desktop and debug convenience, but make BUNDLE_ID required (FATAL_ERROR) for the store and signing paths: `IOS_TEAM`/`WIDGETBOX_IOS_TEAM`, `ANDROID_KEYSTORE`, and the `<target>_aab` / `<target>_ipa` targets. Also emit a WARNING when an Android or iOS build uses the default.
- **Cost:** the in-repo calls without BUNDLE_ID are `widgetbox_game_ui` (examples/CMakeLists.txt:27), `widgetbox_mobile_smoke` (tests/mobile/CMakeLists.txt:3) and tests/packaging consumer_two/desk. They need an explicit id or are unaffected (they have no team or keystore).

---

## ADDITIVE-LATER

### A1. Pure test helpers in public namespaces
- `app.hpp:56` `wb::waitTimeoutMs(...)`
- `sdl3.hpp:33` `toLogicalFactor`, `:40` `safeInsetsFromRect`, `:783` `phonePlaces`
- `native.hpp:209-213` `androidHapticConstant`, `AppleHaptic`, `appleHaptic`
- Each is a one-line formula exposed so tests can reach it. Removing one later is a break, but keeping one costs nothing. A `detail::` move now would be tidy: tests 12+9+9+6+11+5, src 3 each. Not BREAK-NOW, because nothing about them constrains the implementation. docs/guides/mobile.md:443 says native's text-scale and keyboard conversions are public *on purpose* ("so a host can test its own wiring"), so leave those. The haptic mappers and the sdl3/app helpers have no such rationale.

### A2. `native::showDocumentPicker` / `PickerRequest`: iOS plumbing in the public header
- `native.hpp:216-238`. `PickerRequest{mode, extensions, many}`: `many` duplicates `FileDialogMode::OpenMultiple` (file_system.hpp:55). The callback is `std::function<void(bool accepted, std::vector<std::string> paths)>`, where the sibling `wb::FileSystem::showSystemPicker` delivers `const FileDialogResult&` (sdl3.hpp:764). If it stays public, its callback signature is a loadFont-style trap (no error, no chosen filter). The real public entry point is `sdl3::FileSystem::showSystemPicker`, so moving these to `native::detail` is the fix. Sites: src 8, tests 4. Grade ADDITIVE-LATER only because hosts have no reason to call it. Promote it to BREAK-NOW if the controller wants a clean `native` header.

### A3. `sdl3::FileSystem::setContextLink` / `setSystemPicker` are public "Internal" methods
- `sdl3.hpp:767-770`. Their parameter types are `detail::ContextLink` / `detail::PickerImpl`, which are incomplete for users, so hiding them behind a friend later breaks only code that names `detail::`. They should be moved to a friend eventually. Sites: src 3, tests 15.

### A4. Direction parameters: bool in one place, int sign in another
- `code_editor.hpp:297` `bool nextDiagnostic(bool forward = true)` and `editing.hpp:135` `bool moveLines(TextEdit&, int direction)`. Both could take an enum (the house has `NavDirection`, widget.hpp). An enum overload can be added later and the old form deprecated. Sites: nextDiagnostic src 10 / tests 16, moveLines src 2 / tests 4.

### A5. Stats and state type placement in the LSP client
- `lsp_client.hpp:70,73` declare `LspState` and `LspStats` at namespace level. Every other Stats in the slice is nested (`CodeEditor::Stats` :343, `Highlighter::Stats` highlighter.hpp:263, `sdl3::Renderer::Stats` :376, `vulkan::Renderer::Stats` :351, `Presenter::Stats` :617), and `Presenter::Status` is nested too. A `LspClient::Stats` / `LspClient::State` alias can be added later. `resetStats()` exists on CodeEditor and Highlighter only.

### A6. `vulkan::DeviceCreateInfo::onMessage` callback signature
- `vulkan.hpp:411` `std::function<void(MessageSeverity, std::string_view)>`. Validation users often want the VUID or message id and type. A struct argument now would make this extensible, but a second `onMessageEx` field can be added later because the struct is an aggregate with the field at the end. Low risk.

### A7. Device-loss naming inside vulkan
- `Renderer::setDeviceLost/deviceLost` (vulkan.hpp:307-308) vs `Device::lost()` / `injectDeviceLost` (:481, :486). Aliases can be added later.

### A8. `sdl3::setAppIcon(const unsigned char*, std::size_t)`
- `sdl3.hpp:72`. Every other byte buffer in the slice is `std::span<const std::byte>`: `writeFile` :64, `CustomShaderDesc` :150, `codeFontData` code_font.hpp:381. A span overload can be added later. It is called by generated code (cmake/WidgetBoxAppIconSource.cmake). Sites: src 4, tests 4.

### A9. `code::Json` converts char implicitly to Int
- `json.hpp:33-45`. `Json('x')` is the Int 120. This is documented, but `obj.set("sep", ',')` is an easy bug. Deleting the char-type constructors later only breaks code that is already wrong. Optional: `= delete` them now.

Also considered and not reported: `App::iterate(bool mayBlock)` (a bool parameter, but only one, and the doc is clear), `code::Feature` as an unscoped bit enum (see Conventions: it has precedent in `WidgetState`), and `LspServerConfig::command` vs `ProcessSpec::args` naming.

---

## DOC

### D1. The `wb_add_app` synopsis omits ASSETS
- `cmake/WidgetBoxApp.cmake:3`. The synopsis lists `SOURCES/BUNDLE_ID/DISPLAY_NAME/VERSION`, and the packaging keyword list (:21-27) does not mention `ASSETS` either. It is parsed at :234 and documented in README.md:513 and packaging.md:34. Add `[ASSETS <dir>]`.

### D2. `lsp_transport.hpp` has no WB_CODE_HAS_LSP guard
- `lsp_client.hpp:21` and `lsp_servers.hpp:215` `#error` without LSP, but `lsp_transport.hpp` does not. Its `stdioTransport` is compiled only with LSP (src/code/CMakeLists.txt:10 filters out `lsp_*.cpp`), so a non-LSP build gets a link error instead of the clear message. Add the same guard, or document that the header is LSP-only.

### D3. `app.hpp:246` has an over-long doc line
- The ThemeFile diagnostics paragraph runs "...then options.onDiagnostics is called if set. On phones (mobile()) watch is forced off: there is no hot reload." on one line. This is formatting only. The content matches the code.

---

## Other (not API grades)
- **Release checklist (must do at the 1.0 tag):** `cmake/WidgetBoxInstall.cmake:200-202` still writes `COMPATIBILITY SameMinorVersion` with the comment "0.x: a minor version may break compatibility." For 1.x this must become `SameMajorVersion`. Otherwise `find_package(WidgetBox 1.0)` rejects an installed 1.1, which contradicts the 1.0 promise.
- Exported targets: `widgetbox::core`, `text`, `sdl3`, `code`, `vulkan`, `native`, plus link-only internals `widgetbox::wb_freetype` and `widgetbox::wb_harfbuzz` when FreeType/HarfBuzz are fetched (WidgetBoxInstall.cmake:95-102). Those two are visible in the namespace, which is acceptable. There is no umbrella `widgetbox::widgetbox` target; one can be added later.
- `WB_CODE_HAS_LSP` / `WB_CODE_HAS_FONT` are PUBLIC compile definitions of widgetbox::code (src/code/CMakeLists.txt:46-61). Consumers will test them, so treat the names as frozen.
- `wb_add_app`'s `_WB_INTERNAL_WARNINGS` option sits in the public argument list (WidgetBoxApp.cmake:233-234). It is underscore-prefixed and documented as internal. Acceptable.

---

## Conventions observed (for cross-checking slices)
- **Single-handler setters:** two patterns. `setXHandler(fn)` replaces (Window::setCloseHandler), and `native::Platform::setWake(fn)` replaces. `App::onBack/onLifecycle` replace under an `on` name (B1). `sdl3::Platform` uses public `std::function` fields (B2).
- **Signals:** `Signal<...> pastTenseName` plus a fluent `onPastTenseName(fn)` connector returning `Derived&` (CodeEditor: definitionRequested/definitionsFound/diagnosticsChanged; LspClient: stateChanged/messageShown/logged). Followed consistently in code/.
- **Non-widget helpers (CodeEditor, Highlighter):** fluent setters return `Self&`; commands return `bool` ("did something").
- **Factories:** `static std::unique_ptr<T> create(..., std::string* error = nullptr)` returns null on failure (vulkan Renderer/Device/Presenter). sdl3 uses `createOwning/createBorrowing` with SDL_SetError instead. LspClient uses `static std::shared_ptr<LspClient> start(...)` with a private-token public ctor. parseJson takes `JsonError*`. ProcessLauncher::start takes `std::string*`.
- **Option structs:** `XOptions` (AppOptions, RendererOptions, CodeOptions), `XCreateInfo` (vulkan, mirroring Vk naming), `XConfig` (LspServerConfig, LanguageConfig). All are aggregates with defaults and new fields go at the end.
- **Stats:** a nested `struct Stats` with `stats()` (by value in sdl3, `const&` in vulkan and code), and `resetStats()` only in code/. LspStats is namespace-level (A5).
- **Test access:** a `detail::XAccess` friend (App, native::Platform, vulkan Renderer/Presenter/Frame), but public `inject*` methods on renderers, Device and Presenter (B3).
- **Units:** seconds as `double` for timeouts and refreshes (kFoldRefreshSeconds, LspServerConfig timeouts) and `float` for transitions (followSystemAppearance). Pixel sizes are `int` in registerExternal and `uint32_t` in RenderTarget/VkExtent2D. Layout units are float.
- **Ownership:** the host owns helpers (CodeEditor, Highlighter, plug-ins with a non-owning `Highlighter*`). Services and lexers are `shared_ptr` (const for Lexer). Backends return `unique_ptr`. App returns `shared_ptr` for FileSystem/ProcessLauncher, `T&` for Context/Window/Platform, and nullable `T*` for renderer().
- **Enums:** mostly `enum class X : std::uint8_t`. LSP-numbered enums keep LSP's values (Severity = 1.., CompletionKind = 1..). Bit sets come in three styles across the library: structs of bools (Modifiers, PlatformCapabilities, SafeAreaBleed), unscoped `kX` (dock/dialog Edge), and prefixed unscoped names (`code::Feature`: FeatureCompletion; `WidgetState`).
- **Naming:** bool queries are mostly bare adjectives (`paused()`, `owning()`, `complete()`, `hoverOpen()`), with some `is` prefixes (`isPendingShow`, `Json::isNull`). The house mixes both (`isOpen`, `isFloating` elsewhere), so this is not reported.
