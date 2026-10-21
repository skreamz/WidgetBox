#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

enum class WindowId : std::uint32_t {};

struct WindowDesc {
    std::string title{};
    Size size{800, 600};
    float dpiScale = 1.0f;
    // Asks the platform for its own OS window. Without a platform that supports multiple
    // windows, the window is still created logically and Window::isFallbackFloating() is true.
    bool detached = false;
};

// R8 textures are coverage masks: the texel is coverage, sampled as (1, 1, 1, r). Glyph atlases are R8.
enum class PixelFormat { RGBA8, R8 };

constexpr int bytesPerPixel(PixelFormat f) { return f == PixelFormat::RGBA8 ? 4 : 1; }

struct TextureDesc {
    int width;
    int height;
    PixelFormat format;
};

// One window's frame. `drawList` is valid only for the duration of RendererBackend::render.
struct FrameOutput {
    WindowId window;
    Size pixelSize;  // window size * dpiScale (userScale does not apply)
    float scale;     // dpiScale * userScale: layout units to physical pixels
    const DrawList* drawList;
};

// Turns draw lists into pixels. Never owned by the Context; the backend decides whether it owns
// or borrows the host's GPU submission (spec 6.2).
class RendererBackend {
public:
    virtual ~RendererBackend() = default;
    // Calling it for an id the renderer already holds replaces that texture (Context::resume
    // relies on this to replay textures changed while suspended).
    virtual void createTexture(TextureId, const TextureDesc&, std::span<const std::byte> pixels) = 0;
    virtual void updateTexture(TextureId, int x, int y, int w, int h, std::span<const std::byte> pixels) = 0;
    virtual void destroyTexture(TextureId) = 0;
    virtual void render(std::span<const FrameOutput>) = 0;
};

// OS services. Never owned by the Context.
class PlatformBackend {
public:
    enum class Cursor { Arrow, IBeam, Hand, ResizeH, ResizeV, Move };

    virtual ~PlatformBackend() = default;
    virtual bool supportsMultipleWindows() const = 0;
    virtual void createWindow(WindowId, const WindowDesc&) = 0;
    virtual void destroyWindow(WindowId) = 0;
    virtual void setWindowRect(WindowId, Rect screenLogical) = 0;
    virtual void setWindowTitle(WindowId, std::string_view) = 0;
    virtual void setClipboardText(std::string_view) = 0;
    virtual std::string clipboardText() = 0;
    virtual void setCursor(Cursor) = 0;
};

}  // namespace wb
