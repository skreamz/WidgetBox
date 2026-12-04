// widgetbox_icon: the Android, iOS and desktop icon sets. Host-only tooling; not a public API.
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "icon_image.hpp"

namespace wbicon {

// A solid colour, or (isColor false) an image that fills the layer.
struct Background {
    bool isColor = true;
    std::uint8_t r = 255, g = 255, b = 255;
    std::unique_ptr<Source> image;
};

// Each clears <outDir> first (only the files it owns: the listed names and directories), then
// writes. They return false and set error when a file cannot be removed, encoded or written.

// resDir is a res/ root: mipmap-*/ic_launcher_foreground.png (and _background.png for an image),
// values/ic_launcher_background.xml (for a colour), mipmap-anydpi-v26/ic_launcher{,_round}.xml.
bool writeAndroid(const Source&, const Background&, const std::string& resDir, std::string& error);

// appIconSetDir is .../Assets.xcassets/AppIcon.appiconset (removed whole); the parent gets
// Contents.json.
bool writeIos(const Source&, const Background&, const std::string& appIconSetDir, std::string& error);

// icon.ico (16, 24, 32, 48, 64, 128, 256) and icon-256.png.
bool writeDesktop(const Source&, const std::string& outDir, std::string& error);

}  // namespace wbicon
