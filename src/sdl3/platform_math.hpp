#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_video.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::sdl3::detail {

// A language and its country (empty when there is none), as SDL_Locale has them.
struct LanguageAndCountry {
  std::string_view language, country;
};

// Tags such as "fr-CA" for preferredLanguages, in order, each once.
std::vector<std::string> languageTags(std::span<const LanguageAndCountry> locales);

// v rounded to the nearest int, clamped to int's range first so a huge (or infinite) value
// never overflows lround or the cast; NaN is 0.
inline int roundToInt(double v) {
  if (std::isnan(v)) return 0;
  constexpr double lo = std::numeric_limits<int>::min(), hi = std::numeric_limits<int>::max();
  return static_cast<int>(std::llround(std::clamp(v, lo, hi)));
}

// SDL window coordinate for a platform-logical length: logical / factor, rounded, at least 1.
// `factor` is toLogicalFactor(pixelDensity, displayScale).
inline int sdlCoord(float logical, float factor) {
  return std::max(1, roundToInt(static_cast<double>(logical) / static_cast<double>(factor)));
}

// A text input area in SDL window coordinates (SDL_SetTextInputArea's rect and cursor).
struct SdlTextInputArea {
    struct {
        int x, y, w, h;
    } rect;
    int cursor;
};

// Converts a platform-logical text input area with the window's cached factor (the inverse of
// toLogical): x and y floored, w and h ceiled, the cursor offset rounded. `zeroHeight` (iOS) sends
// a height of 0: SDL's UIKit view controller shifts its whole view up to uncover the text input
// rect only when that rect has a height (SDL_uikitviewcontroller.m updateKeyboard), and WidgetBox's
// keyboard avoidance does that job instead; x, y and the width still place the IME.
inline SdlTextInputArea sdlTextInputArea(Rect logical, float cursorOffset, float factor, bool zeroHeight = false) {
    auto conv = [factor](float v) { return v / factor; };
    return {{static_cast<int>(std::floor(conv(logical.x))), static_cast<int>(std::floor(conv(logical.y))),
             static_cast<int>(std::ceil(conv(logical.w))),
             zeroHeight ? 0 : static_cast<int>(std::ceil(conv(logical.h)))},
            static_cast<int>(std::lround(conv(cursorOffset)))};
}

// SDL's text input properties for TextInputOptions (SDL_StartTextInputWithProperties).
// TextInputOptions::returnKey has no SDL property on any platform: it is ignored.
struct SdlTextInputProps {
    SDL_TextInputType type;
    bool autocorrect;
    // SDL_PROP_TEXTINPUT_ANDROID_INPUTTYPE_NUMBER (an Android InputType), or 0 to leave it unset.
    // SDL maps SDL_TEXTINPUT_TYPE_NUMBER on Android to a keypad without a decimal point, while
    // iOS's has one; Number asks for it on Android too (TYPE_CLASS_NUMBER |
    // TYPE_NUMBER_FLAG_DECIMAL). Url, Phone and Search have no SDL type: they are text elsewhere
    // and set Android's input type. Once it is set SDL on Android ignores the capitalisation and
    // autocorrect properties, so their flags are put in it here, as SDL would have.
    int androidInputType;
    // SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER (an SDL_Capitalization), or -1 to leave it unset
    // (SDL then picks by type: sentences for text, words for names, none for the rest).
    int capitalization;
};

// The SDL_Capitalization for c, -1 for Default.
inline int sdlCapitalization(Capitalization c) {
    switch (c) {
    case Capitalization::Off: return SDL_CAPITALIZE_NONE;
    case Capitalization::Sentences: return SDL_CAPITALIZE_SENTENCES;
    case Capitalization::Words: return SDL_CAPITALIZE_WORDS;
    case Capitalization::Characters: return SDL_CAPITALIZE_LETTERS;
    case Capitalization::Default: break;
    }
    return -1;
}

inline SdlTextInputProps sdlTextInputProps(const TextInputOptions& o) {
    // android.text.InputType.
    constexpr int kClassText = 0x1, kClassNumber = 0x2, kClassPhone = 0x3;
    constexpr int kNumberDecimal = 0x2000;
    constexpr int kVariationUri = 0x10;
    constexpr int kCapCharacters = 0x1000, kCapWords = 0x2000, kCapSentences = 0x4000;
    constexpr int kAutoCorrect = 0x8000, kAutoComplete = 0x10000;
    const int cap = sdlCapitalization(o.capitalization);
    // A text class's flags for capitalisation `c` (an SDL_Capitalization) and autocorrect.
    const auto textFlags = [&](int c) {
        int flags = o.autocorrect ? kAutoCorrect | kAutoComplete : 0;
        if (c == SDL_CAPITALIZE_LETTERS) flags |= kCapCharacters;
        else if (c == SDL_CAPITALIZE_WORDS) flags |= kCapWords;
        else if (c == SDL_CAPITALIZE_SENTENCES) flags |= kCapSentences;
        return flags;
    };
    switch (o.kind) {
    case TextInputKind::Number:
        return {SDL_TEXTINPUT_TYPE_NUMBER, o.autocorrect, kClassNumber | kNumberDecimal, -1};
    case TextInputKind::Password:
        return {SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN, false, 0, -1};
    case TextInputKind::Email:
        return {SDL_TEXTINPUT_TYPE_TEXT_EMAIL, o.autocorrect, 0, cap};
    case TextInputKind::Name:
        return {SDL_TEXTINPUT_TYPE_TEXT_NAME, o.autocorrect, 0, cap};
    case TextInputKind::Url: {
        // No capitals by default: on every platform, through the property too.
        const int c = cap < 0 ? SDL_CAPITALIZE_NONE : cap;
        return {SDL_TEXTINPUT_TYPE_TEXT, o.autocorrect, kClassText | kVariationUri | textFlags(c), c};
    }
    case TextInputKind::Phone:
        return {SDL_TEXTINPUT_TYPE_TEXT, o.autocorrect, kClassPhone, cap};
    case TextInputKind::Search:
        // SDL's text default when unset: sentences.
        return {SDL_TEXTINPUT_TYPE_TEXT, o.autocorrect, kClassText | textFlags(cap < 0 ? SDL_CAPITALIZE_SENTENCES : cap),
                cap};
    case TextInputKind::Text:
        break;
    }
    return {SDL_TEXTINPUT_TYPE_TEXT, o.autocorrect, 0, cap};
}

// Whether setTextInput must stop text input before starting it with `next`: it runs (`active`)
// with other options than `last` (or with unknown ones). SDL applies new hints only when it shows
// the keyboard (Android), so changed hints need a stop and a start.
inline bool sdlTextInputNeedsRestart(bool active, const std::optional<TextInputOptions>& last,
                                     const TextInputOptions& next) {
    return active && (!last || *last != next);
}

// PlatformBackend::windowScale for a window whose logical factor (platform logical units per
// SDL coordinate) is `factor`: SDL coordinates per platform logical unit, 1 for a factor that
// is not finite and positive.
inline float desktopScale(float factor) { return std::isfinite(factor) && factor > 0 ? 1.0f / factor : 1.0f; }

// Size limits in SDL window coordinates; 0 is no limit.
struct SdlLimits {
  int minW, minH, maxW, maxH;
};

// Converts limits with a window's logical factor: a minimum up and a maximum down, so the window
// never ends outside the logical limits by a rounding step, and a maximum never below its minimum.
inline SdlLimits sdlLimits(const WindowLimits& l, float factor) {
  // Less than a hundredth of a coordinate over a whole number is the conversion's own error.
  constexpr double kNoise = 0.01;
  const auto coords = [factor](float v) { return static_cast<double>(v) / static_cast<double>(factor); };
  const auto low = [&](float v) { return v > 0.f ? std::max(1, roundToInt(std::ceil(coords(v) - kNoise))) : 0; };
  const auto high = [&](float v, int min) {
    return v > 0.f ? std::max({1, min, roundToInt(std::floor(coords(v) + kNoise))}) : 0;
  };
  SdlLimits s{low(l.min.w), low(l.min.h), 0, 0};
  s.maxW = high(l.max.w, s.minW);
  s.maxH = high(l.max.h, s.minH);
  return s;
}

// `s` within `l`. As Window::limits() reads them, NaN, infinite and negative limits are 0: no limit.
inline Size withinLimits(Size s, const WindowLimits& l) {
  const auto clean = [](float v) { return std::isfinite(v) && v > 0.f ? v : 0.f; };
  const float maxW = clean(l.max.w), maxH = clean(l.max.h);
  if (maxW > 0.f) s.w = std::min(s.w, maxW);
  if (maxH > 0.f) s.h = std::min(s.h, maxH);
  return {std::max(s.w, clean(l.min.w)), std::max(s.h, clean(l.min.h))};
}

// The window state SDL's flags describe: minimised wins over fullscreen, which wins over maximised.
inline WindowState stateFromFlags(SDL_WindowFlags flags) {
  if (flags & SDL_WINDOW_MINIMIZED) return WindowState::Minimized;
  if (flags & SDL_WINDOW_FULLSCREEN) return WindowState::Fullscreen;
  if (flags & SDL_WINDOW_MAXIMIZED) return WindowState::Maximized;
  return WindowState::Normal;
}

inline constexpr SDL_WindowFlags kStateFlags = SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED;

// Whether `type` is a window event that can change the state.
inline bool isStateEvent(Uint32 type) {
  return type == SDL_EVENT_WINDOW_MAXIMIZED || type == SDL_EVENT_WINDOW_MINIMIZED ||
         type == SDL_EVENT_WINDOW_RESTORED || type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN ||
         type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN || type == SDL_EVENT_WINDOW_SHOWN;
}

// The state flags after a window event, as SDL itself updates them (SDL_SendWindowEvent). The
// Platform follows the events instead of asking SDL_GetWindowFlags, which also answers the
// requests a hidden window has not applied yet.
inline SDL_WindowFlags stateFlagsAfter(SDL_WindowFlags flags, Uint32 type) {
  switch (type) {
    case SDL_EVENT_WINDOW_MAXIMIZED: return (flags & ~SDL_WINDOW_MINIMIZED) | SDL_WINDOW_MAXIMIZED;
    case SDL_EVENT_WINDOW_MINIMIZED: return (flags & ~SDL_WINDOW_MAXIMIZED) | SDL_WINDOW_MINIMIZED;
    case SDL_EVENT_WINDOW_RESTORED: return flags & ~(SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED);
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: return flags | SDL_WINDOW_FULLSCREEN;
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: return flags & ~SDL_WINDOW_FULLSCREEN;
    case SDL_EVENT_WINDOW_SHOWN: return flags & ~SDL_WINDOW_MINIMIZED;
    default: return flags;
  }
}

// Whether the platform takes a request for `s`. A phone has fullscreen only (SDL's minimise would
// send the whole app to the background).
inline bool windowStateOffered(WindowState s, bool phone) { return !phone || s == WindowState::Fullscreen; }

// Platform::capabilities: `phone` is Android or iOS, `positions` whether the video driver gives
// clients global window positions (not Wayland).
inline PlatformCapabilities platformCapabilities(bool phone, bool positions) {
  PlatformCapabilities c;
  c.windowStates = true;
  if (phone) return c;
  c.windowLimits = true;
  c.raiseWindows = true;
  if (positions) {
    c.windowPositions = true;
    c.moveWindows = true;
    c.previewWindows = true;
    c.globalPointer = true;
    c.pointerCapture = true;
    c.displays = true;
  }
  return c;
}

// Platform-logical size of a window that is pw x ph physical pixels at `dpiScale`.
inline Size logicalFromPixels(int pw, int ph, float dpiScale) {
  return Size{static_cast<float>(pw) / dpiScale, static_cast<float>(ph) / dpiScale};
}

// Resizes `w` to pw x ph physical pixels at the dpi scale it has (which may differ from the
// display's, if setDpiScale rejected that); a no-op when the logical size is unchanged.
inline void resizeToPixels(Window& w, int pw, int ph) {
  const Size logical = logicalFromPixels(pw, ph, w.dpiScale());
  if (w.size().w != logical.w || w.size().h != logical.h) w.resize(logical);
}

}  // namespace wb::sdl3::detail
