#pragma once

#include <map>
#include <string>
#include <string_view>

#include <widgetbox/context.hpp>
#include <widgetbox/skin.hpp>

namespace scene_editor {

/// The pixel art of the skinned canvas, drawn texel by texel at startup (no image files) and
/// registered as textures of one Context. The Context must outlive the SkinArt's use, and the
/// SkinArt must outlive every resolver call: install resolver() with Context::setTextureResolver
/// and clear it before this object goes.
class SkinArt {
public:
    explicit SkinArt(wb::Context& ctx);

    /// Answers "skin/<name>" (the textures the skin theme names) and "icon/star" (the picture
    /// every Image node shows); anything else is unresolved.
    wb::TextureResolver resolver() const;

private:
    struct Entry {
        wb::TextureId id{wb::TextureId::Invalid};
        wb::Size size{};
        float density = 1;
    };
    std::map<std::string, Entry, std::less<>> byName_;
};

/// The face colour the button art draws behind the label: `tag` 0 is the plain button, 1 primary,
/// 2 danger; `state` 0 is normal, 1 hover, 2 pressed.
wb::Color buttonFaceTone(int tag, int state);

/// The path of the skin theme file, scene_skin.wbtheme in the editor's assets folder.
std::string skinThemePath();

}  // namespace scene_editor
