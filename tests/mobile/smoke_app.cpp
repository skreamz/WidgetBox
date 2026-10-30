// The mobile smoke app. The Android and iOS smoke scripts drive it and wait for its log lines,
// each "WB_SMOKE ..." at INFO in SDL_LOG_CATEGORY_APPLICATION (logcat on Android, the console
// on iOS, stderr on the desktop). The marker texts are an interface: keep them in step with
// tools/mobile/android_smoke.sh and tools/mobile/ios_smoke.sh.
//
// Docking: a DockSpace holds panels A and B tabbed. Once laid out (and again whenever the numbers
// change) the app logs "dock-ready <tabX> <tabY> <dropX> <dropY>": tab B's centre and a point in
// the stack's right side zone, in the screen's physical pixels. The Android script long-presses
// tab B and drags it there; the app logs "dock=split" (from layoutChanged) once B's stack sits
// right of A's.
//
// Beside the dock space sit a NumberField and a ColorButton (Layer 2d-1), so the editing widgets
// are built and painted on the device; the scripts inject no input into them.
//
// Beside them a read-only TextEdit (Layer 2e-1) of three lines, in the dock row (which keeps its
// share of the height, so every tap target stays where it was): once it is laid out and the next
// frame painted it, the app logs "textedit-ready" (once). No input is injected into it.
//
// Under the NumberField and the ColorButton a one-line read-only TextEdit of Lua, coloured by a
// widgetbox::code Highlighter over luaLexer() (Layer 2f-1): once a frame painted it with a
// "keyword" span on line 0, the app logs "code-ready" (once). Built without widgetbox::code
// (WB_HAVE_CODE 0), it logs "code-ready" at the first frame, so the scripts' wait holds.
//
// Flags: --wb-smoke-continuous requests a redraw every frame; --wb-smoke-exit-after=<n> quits
// after n frames.
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/color.hpp>
#include <widgetbox/color_picker.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/main.hpp>
#include <widgetbox/number_field.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/text_edit.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>
#if WB_HAVE_CODE
#include <widgetbox/code.hpp>
#endif

#ifdef __ANDROID__
#include <jni.h>
#endif

// A literal format, so SDL_LogInfo's printf checking still applies.
#define WB_SMOKE_LOG(...) SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE " __VA_ARGS__)

namespace {

const char* lifecycleName(wb::Lifecycle e) {
    switch (e) {
    case wb::Lifecycle::WillEnterBackground: return "WillEnterBackground";
    case wb::Lifecycle::DidEnterBackground: return "DidEnterBackground";
    case wb::Lifecycle::WillEnterForeground: return "WillEnterForeground";
    case wb::Lifecycle::DidEnterForeground: return "DidEnterForeground";
    case wb::Lifecycle::LowMemory: return "LowMemory";
    case wb::Lifecycle::Terminating: return "Terminating";
    case wb::Lifecycle::DeviceReset: return "DeviceReset";
    }
    return "Unknown";
}

// The text field the scripts type into: focusing it starts text input (the on-screen keyboard on
// phones), and every edit logs the whole text ("text=<text>", from `changed`). While it has focus
// it consumes Back ("probe back"): Back with the keyboard up only closes the keyboard, so it
// never counts as the app's Back (onBack).
class TextProbe : public wb::TextField {
public:
    TextProbe() {
        setPlaceholder("Tap here, then type");
        // One typed string may arrive in several events: the whole text is logged each time.
        onChange([](const std::string& text) { WB_SMOKE_LOG("text=%s", text.c_str()); });
    }

    bool handleEvent(const wb::Event& e) override {
        if (const auto* k = std::get_if<wb::KeyEvent>(&e); k && k->key == wb::Key::Back) {
            if (k->down) WB_SMOKE_LOG("probe back");
            return true;
        }
        return wb::TextField::handleEvent(e);
    }
};

// Where the window's pixels start on the screen. On Android the SDL surface sits below the
// status bar (SDL reports no safe insets for it), while `input` injects screen pixels, so this
// asks the view (SDLActivity.mSurface.getLocationOnScreen). Elsewhere, and on any failure, 0, 0.
struct ScreenOffset {
    int x = 0, y = 0;
};
ScreenOffset windowOnScreen() {
    ScreenOffset o;
#ifdef __ANDROID__
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());  // a local reference
    if (!env || !activity) return o;
    jclass cls = env->GetObjectClass(activity);
    jfieldID field = env->GetStaticFieldID(cls, "mSurface", "Lorg/libsdl/app/SDLSurface;");
    jobject surface = field ? env->GetStaticObjectField(cls, field) : nullptr;
    if (surface && !env->ExceptionCheck()) {
        jclass viewCls = env->GetObjectClass(surface);
        jmethodID where = env->GetMethodID(viewCls, "getLocationOnScreen", "([I)V");
        jintArray xy = where ? env->NewIntArray(2) : nullptr;
        if (xy) {
            env->CallVoidMethod(surface, where, xy);
            jint v[2] = {0, 0};
            if (!env->ExceptionCheck()) {
                env->GetIntArrayRegion(xy, 0, 2, v);
                o = {v[0], v[1]};
            }
            env->DeleteLocalRef(xy);
        }
        env->DeleteLocalRef(viewCls);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        o = {};
    }
    if (surface) env->DeleteLocalRef(surface);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
#endif
    return o;
}

struct Flags {
    bool continuous = false;
    std::uint64_t exitAfter = 0;  // 0: never
};

Flags parseFlags(int argc, char* argv[]) {
    Flags f;
    constexpr std::string_view exitAfter = "--wb-smoke-exit-after=";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--wb-smoke-continuous") {
            f.continuous = true;
        } else if (arg.starts_with(exitAfter)) {
            const std::string_view n = arg.substr(exitAfter.size());
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec == std::errc{} && end == n.data() + n.size()) f.exitAfter = v;
            else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE ignoring %s", argv[i]);
        }
    }
    return f;
}

int runSmoke(const Flags& flags) {
    wb::App app{"WidgetBox smoke", {480, 800}};

    auto& page = app.window().root().add<wb::Column>();
    page.setSpacing(8).setPadding(wb::Insets::all(16));
    page.add<wb::Label>("WidgetBox smoke");
    // The dock space, the button, the list and the probe share the spare height 1:2:1:2, so the
    // scripts' tap at 35% of the screen hits the button, their swipe between 55% and 45% the list
    // (it starts there), and their tap at 80% the probe.
    // The dock space shares its row with a column of editing widgets.
    auto& dockRow = page.add<wb::Row>();
    dockRow.setSpacing(8);
    dockRow.layout().preferred.h = 0;
    dockRow.layout().stretch = 1;
    auto& space = dockRow.add<wb::DockSpace>();
    space.layout().preferred.w = 0;
    space.layout().stretch = 1;
    auto& editors = dockRow.add<wb::Column>();
    editors.setSpacing(8);
    editors.add<wb::NumberField>(1.5).setPrefix("X").setDecimals(2);
    editors.add<wb::ColorButton>(wb::ColorF{0.2f, 0.6f, 0.9f, 0.75f});
    // One line of Lua, coloured by the code module's highlighter. As wide as the column the other
    // two make (its own width would narrow the dock space).
    auto& codeEdit = editors.add<wb::TextEdit>("local x = 1");
    codeEdit.setReadOnly(true).setHeightInLines(1, 1);
    codeEdit.layout().preferred.w = 0;
#if WB_HAVE_CODE
    wb::code::Highlighter highlighter(codeEdit, wb::code::luaLexer());
    const std::uint16_t keywordClass = codeEdit.spanClass("keyword");
    // Whether line 0 holds a keyword span ("local").
    auto codeColoured = [&] {
        for (const wb::TextSpan& span : codeEdit.lineSpans(highlighter.layer(), 0))
            if (span.cls == keywordClass) return true;
        return false;
    };
#endif
    // Narrower than its measured width, so the dock space keeps room for its two tabs.
    auto& textEdit = dockRow.add<wb::TextEdit>("TextEdit\nread-only\nthree lines");
    textEdit.setReadOnly(true).setHeightInLines(3, 3);
    textEdit.layout().preferred.w = 112;
    textEdit.layout().stretch = 0;
    wb::DockPanel& panelA = space.addPanel("a", "Panel A");
    panelA.add<wb::Label>("A");
    wb::DockPanel& panelB = space.addPanel("b", "Panel B", {"a", wb::DockSide::Center});
    panelB.add<wb::Label>("B");
    panelA.activate();
    auto stackOf = [](const wb::DockPanel& p) { return dynamic_cast<wb::DockStack*>(p.parent()); };
    bool loggedSplit = false;
    space.onLayoutChanged([&] {
        const wb::DockStack* sa = stackOf(panelA);
        const wb::DockStack* sb = stackOf(panelB);
        if (loggedSplit || !sa || !sb || sa == sb) return;
        if (sb->bounds().x >= sa->bounds().x + sa->bounds().w - 1) {
            loggedSplit = true;
            WB_SMOKE_LOG("dock=split");
        }
    });
    auto& tap = page.add<wb::Button>("Tap");
    tap.layout().stretch = 2;
    tap.onClick([] { WB_SMOKE_LOG("tap"); });
    // A 10 000-row list the scripts swipe: "list-scrolled" once its offset passes one row.
    std::vector<std::string> rows;
    rows.reserve(10000);
    for (int i = 1; i <= 10000; ++i) rows.push_back("Row " + std::to_string(i));
    auto& list = page.add<wb::ListView>();
    list.setModel(std::make_shared<wb::StringListModel>(std::move(rows)));
    // A ScrollArea measures as tall as it may be: preferred 0 leaves its height to the stretch.
    list.layout().preferred.h = 0;
    list.layout().stretch = 1;
    bool loggedScrolled = false;
    list.onScrolled([&](wb::Vec2 offset) {
        if (!loggedScrolled && offset.y > list.rowHeight()) {
            loggedScrolled = true;
            WB_SMOKE_LOG("list-scrolled");
        }
    });
    auto& probe = page.add<TextProbe>();
    probe.layout().stretch = 2;

    // Keyboard markers: while the probe has focus, and after it lost focus until the keyboard is
    // gone, every change of the on-screen keyboard is logged: "keyboard=1" when it shows,
    // "keyboard=0" when it hides (the user may hide it with Back while the probe keeps focus, and
    // a tap on the probe brings it back).
    bool keyboardShown = false, awaitHidden = false;
    probe.blurred.connect([&] { awaitHidden = keyboardShown; });

    bool backHandled = false;
    app.onBack([&] {
        if (backHandled) return false;  // the system action: Android finishes or backgrounds it
        backHandled = true;
        WB_SMOKE_LOG("back handled");
        return true;
    });

    bool awaitResumeFrame = false;
    std::uint64_t framesAtResume = 0;
    app.onLifecycle([&](wb::Lifecycle e) {
        WB_SMOKE_LOG("lifecycle=%s suspended=%d", lifecycleName(e), app.context().suspended() ? 1 : 0);
        if (e == wb::Lifecycle::DidEnterForeground) {
            awaitResumeFrame = true;
            framesAtResume = app.frameCount();
        }
    });

    bool loggedFrame1 = false, loggedFrame10 = false;
    // The frame count at which the TextEdit was first seen laid out (its first row has a
    // rectangle); the marker follows on a later frame, which painted it.
    std::optional<std::uint64_t> textEditLaidOutAt;
    bool loggedTextEdit = false;
    // The same for the highlighted TextEdit, once it also holds its keyword span.
    std::optional<std::uint64_t> codeColouredAt;
    bool loggedCode = false;
    std::string lastGeometry, lastDock;
    // windowOnScreen() (JNI calls on Android), asked again only when the geometry changes.
    std::optional<ScreenOffset> screenAt;
    while (app.iterate(true)) {
        const std::uint64_t frames = app.frameCount();
        if (frames >= 1 && !loggedFrame1) {
            loggedFrame1 = true;
            WB_SMOKE_LOG("frames=1");
        }
        if (frames >= 10 && !loggedFrame10) {
            loggedFrame10 = true;
            WB_SMOKE_LOG("frames=10");
        }
        if (!textEditLaidOutAt && !textEdit.bounds().empty() && textEdit.rectAt({0, 0}))
            textEditLaidOutAt = frames;
        if (!loggedTextEdit && textEditLaidOutAt && frames > *textEditLaidOutAt) {
            loggedTextEdit = true;
            WB_SMOKE_LOG("textedit-ready");
        }
#if WB_HAVE_CODE
        if (!codeColouredAt && !codeEdit.bounds().empty() && codeEdit.rectAt({0, 0}) && codeColoured())
            codeColouredAt = frames;
#else
        if (!codeColouredAt && frames >= 1) codeColouredAt = 0;  // nothing to wait for
#endif
        if (!loggedCode && codeColouredAt && frames > *codeColouredAt) {
            loggedCode = true;
            WB_SMOKE_LOG("code-ready");
        }
        if (awaitResumeFrame && frames > framesAtResume) {
            awaitResumeFrame = false;
            WB_SMOKE_LOG("frame-after-resume");
        }

        if (frames >= 1) {
            const wb::Window& w = app.window();
            const wb::Insets s = w.safeInsets();
            char geometry[160];
            std::snprintf(geometry, sizeof geometry, "size=%.0fx%.0f dpi=%g safe=%.0f,%.0f,%.0f,%.0f",
                          static_cast<double>(w.size().w), static_cast<double>(w.size().h),
                          static_cast<double>(w.dpiScale()), static_cast<double>(s.left),
                          static_cast<double>(s.top), static_cast<double>(s.right),
                          static_cast<double>(s.bottom));
            if (lastGeometry != geometry) {
                lastGeometry = geometry;
                screenAt.reset();
                WB_SMOKE_LOG("%s", geometry);
            }

            // The dock points in the screen's physical pixels: layout units times the UI zoom
            // (platform logical units), times the window's pixels per logical unit, plus where the
            // window starts on the screen. Logged while A and B share a stack.
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(app.platform().sdlWindow(w.id()), &pw, &ph);
            const wb::DockStack* sb = stackOf(panelB);
            if (!loggedSplit && sb && pw > 0 && w.size().w > 0 && stackOf(panelA) == sb) {
                const double k = static_cast<double>(app.context().userScale()) * pw /
                                 static_cast<double>(w.size().w);
                const wb::Rect tab = sb->bar().tabRect(sb->indexOfPage(panelB));
                const wb::Rect bar = sb->bar().bounds();
                const wb::Rect b = sb->bounds();
                const double tabX = tab.x + tab.w / 2.0, tabY = tab.y + tab.h / 2.0;
                const double top = bar.y + bar.h;
                const double dropX = b.x + b.w * 0.9, dropY = top + (b.y + b.h - top) / 2.0;
                if (!screenAt) screenAt = windowOnScreen();
                const ScreenOffset at = *screenAt;
                char dock[96];
                std::snprintf(dock, sizeof dock, "dock-ready %ld %ld %ld %ld",
                              std::lround(tabX * k) + at.x, std::lround(tabY * k) + at.y,
                              std::lround(dropX * k) + at.x, std::lround(dropY * k) + at.y);
                if (lastDock != dock && !tab.empty()) {
                    lastDock = dock;
                    WB_SMOKE_LOG("%s", dock);
                }
            }
        }

        // Once "hello" was typed, focus the button: that stops text input and closes the
        // keyboard before the script presses Back.
        if (probe.hasFocus() && probe.text().ends_with("hello")) tap.focus();

        if (probe.hasFocus() || awaitHidden) {
            const bool shown = SDL_ScreenKeyboardShown(app.platform().sdlWindow(app.window().id()));
            if (shown != keyboardShown) {
                keyboardShown = shown;
                WB_SMOKE_LOG("keyboard=%d", shown ? 1 : 0);
            }
            if (!shown) awaitHidden = false;
        }

        if (flags.exitAfter > 0 && frames >= flags.exitAfter) app.quit(0);
        if (flags.continuous) app.context().requestRedraw();
    }
    return 0;  // every quit path (exit-after, Back, SDL_EVENT_QUIT, Terminating) quits with 0
}

}  // namespace

int main(int argc, char* argv[]) {
    int code = 1;
    try {
        code = runSmoke(parseFlags(argc, argv));
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE error: %s", e.what());
    }
    WB_SMOKE_LOG("quit code=%d", code);
    return code;
}
