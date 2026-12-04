#include "icon_sets.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace wbicon {
namespace {

bool removeOwned(const fs::path& p, bool recursive, std::string& error) {
    std::error_code ec;
    if (recursive) fs::remove_all(p, ec);
    else fs::remove(p, ec);
    if (ec) {
        error = p.string() + ": cannot remove: " + ec.message();
        return false;
    }
    return true;
}

bool writeFile(const fs::path& path, const void* data, std::size_t size, std::string& error) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        error = path.parent_path().string() + ": cannot create directory: " + ec.message();
        return false;
    }
    std::ofstream f(path, std::ios::binary);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    f.close();
    if (!f) {
        error = path.string() + ": cannot write file";
        return false;
    }
    return true;
}

bool writeText(const fs::path& path, const std::string& text, std::string& error) {
    return writeFile(path, text.data(), text.size(), error);
}

bool writeImage(const fs::path& path, const Image& im, std::string& error, bool rgb = false) {
    const std::vector<std::uint8_t> png = rgb ? encodePngRgb(im) : encodePng(im);
    if (png.empty()) {
        error = path.string() + ": PNG encoding failed";
        return false;
    }
    return writeFile(path, png.data(), png.size(), error);
}

const char* const kDensity[] = {"mdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi"};
const int kLayerPx[] = {108, 162, 216, 324, 432};

std::string hex2(unsigned v) {
    static const char* digits = "0123456789ABCDEF";
    return std::string{digits[(v >> 4) & 15], digits[v & 15]};
}

std::string adaptiveXml(bool colorBackground) {
    return std::string("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                       "<adaptive-icon xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
                       "    <background android:drawable=\"") +
           (colorBackground ? "@color/ic_launcher_background" : "@mipmap/ic_launcher_background") +
           "\"/>\n"
           "    <foreground android:drawable=\"@mipmap/ic_launcher_foreground\"/>\n"
           "    <monochrome android:drawable=\"@mipmap/ic_launcher_foreground\"/>\n"
           "</adaptive-icon>\n";
}

// The background layer at a size: a solid colour, or the image filling the layer.
Image backgroundLayer(const Background& bg, int size) {
    if (bg.isColor || !bg.image) return solid(size, bg.r, bg.g, bg.b);
    return render(*bg.image, size, 1.0);
}

struct IosEntry {
    const char* idiom;
    const char* points;  // as written in "size" and in the file name
    double pointsValue;
    int scale;
};

const IosEntry kIos[] = {
    {"iphone", "20", 20, 2},   {"iphone", "20", 20, 3},   {"iphone", "29", 29, 2},   {"iphone", "29", 29, 3},
    {"iphone", "40", 40, 2},   {"iphone", "40", 40, 3},   {"iphone", "60", 60, 2},   {"iphone", "60", 60, 3},
    {"ipad", "20", 20, 1},     {"ipad", "20", 20, 2},     {"ipad", "29", 29, 1},     {"ipad", "29", 29, 2},
    {"ipad", "40", 40, 1},     {"ipad", "40", 40, 2},     {"ipad", "76", 76, 1},     {"ipad", "76", 76, 2},
    {"ipad", "83.5", 83.5, 2}, {"ios-marketing", "1024", 1024, 1},
};

}  // namespace

bool writeAndroid(const Source& src, const Background& bg, const std::string& resDir, std::string& error) {
    const fs::path res(resDir);
    for (const char* d : kDensity) {
        const fs::path m = res / (std::string("mipmap-") + d);
        if (!removeOwned(m / "ic_launcher_foreground.png", false, error)) return false;
        if (!removeOwned(m / "ic_launcher_background.png", false, error)) return false;
    }
    if (!removeOwned(res / "mipmap-anydpi-v26" / "ic_launcher.xml", false, error)) return false;
    if (!removeOwned(res / "mipmap-anydpi-v26" / "ic_launcher_round.xml", false, error)) return false;
    if (!removeOwned(res / "values" / "ic_launcher_background.xml", false, error)) return false;

    for (int i = 0; i < 5; ++i) {
        const fs::path m = res / (std::string("mipmap-") + kDensity[i]);
        // Scaled to 66/108 of the layer: the adaptive-icon safe zone.
        if (!writeImage(m / "ic_launcher_foreground.png", render(src, kLayerPx[i], 66.0 / 108.0), error)) return false;
        if (!bg.isColor && !writeImage(m / "ic_launcher_background.png", backgroundLayer(bg, kLayerPx[i]), error)) return false;
    }
    if (bg.isColor) {
        const std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<resources>\n    <color name=\"ic_launcher_background\">#" +
                                hex2(bg.r) + hex2(bg.g) + hex2(bg.b) + "</color>\n</resources>\n";
        if (!writeText(res / "values" / "ic_launcher_background.xml", xml, error)) return false;
    }
    const std::string adaptive = adaptiveXml(bg.isColor);
    return writeText(res / "mipmap-anydpi-v26" / "ic_launcher.xml", adaptive, error) &&
           writeText(res / "mipmap-anydpi-v26" / "ic_launcher_round.xml", adaptive, error);
}

bool writeIos(const Source& src, const Background& bg, const std::string& appIconSetDir, std::string& error) {
    const fs::path set(appIconSetDir);
    if (!removeOwned(set, true, error)) return false;
    std::string json = "{\n  \"images\": [\n";
    std::vector<std::string> done;
    for (std::size_t i = 0; i < sizeof(kIos) / sizeof(kIos[0]); ++i) {
        const IosEntry& e = kIos[i];
        const std::string file = std::string("icon-") + e.points + "@" + std::to_string(e.scale) + "x.png";
        bool seen = false;
        for (const std::string& d : done) seen = seen || d == file;
        if (!seen) {  // same points and scale on iPhone and iPad: one file
            const int px = static_cast<int>(e.pointsValue * e.scale + 0.5);
            // Flatten over the background, then over white in case the background has holes, and
            // write it without an alpha channel (RGB): App Store Connect rejects an iOS icon that
            // has one (ITMS-90717), even when every pixel is opaque.
            const Image flat = over(over(render(src, px, 1.0), backgroundLayer(bg, px)), solid(px, 255, 255, 255));
            if (!writeImage(set / file, flat, error, true)) return false;
            done.push_back(file);
        }
        json += std::string("    {\"size\":\"") + e.points + "x" + e.points + "\",\"idiom\":\"" + e.idiom +
                "\",\"filename\":\"" + file + "\",\"scale\":\"" + std::to_string(e.scale) + "x\"}" +
                (i + 1 < sizeof(kIos) / sizeof(kIos[0]) ? ",\n" : "\n");
    }
    json += "  ],\n  \"info\": {\"version\":1,\"author\":\"xcode\"}\n}\n";
    if (!writeText(set / "Contents.json", json, error)) return false;
    return writeText(set.parent_path() / "Contents.json", "{\n  \"info\": {\"version\":1,\"author\":\"xcode\"}\n}\n", error);
}

bool writeDesktop(const Source& src, const std::string& outDir, std::string& error) {
    const fs::path out(outDir);
    if (!removeOwned(out / "icon.ico", false, error)) return false;
    if (!removeOwned(out / "icon-256.png", false, error)) return false;
    std::vector<Image> sizes;
    for (int s : {16, 24, 32, 48, 64, 128, 256}) sizes.push_back(render(src, s, 1.0));
    const std::vector<std::uint8_t> ico = encodeIco(sizes);
    if (ico.empty()) {
        error = (out / "icon.ico").string() + ": ICO encoding failed";
        return false;
    }
    if (!writeFile(out / "icon.ico", ico.data(), ico.size(), error)) return false;
    return writeImage(out / "icon-256.png", sizes.back(), error);
}

}  // namespace wbicon
