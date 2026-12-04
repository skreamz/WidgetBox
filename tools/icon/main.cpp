// widgetbox_icon --set android|ios|desktop --source <file> [--background <#RRGGBB|file>] --out <dir>
// widgetbox_icon --help
//
// What --out names depends on --set:
//   android  a res/ root: mipmap-*/ and values/ are written inside it.
//   ios      the Assets.xcassets directory: AppIcon.appiconset is written inside it.
//   desktop  a plain directory that receives icon.ico and icon-256.png.
//
// Exit codes: 0 success (and --help); 2 a bad argument, source or background; 1 a write failure.
#include <cstdio>
#include <memory>
#include <string>

#include "icon_sets.hpp"

namespace {

int fail(const std::string& message, int code = 2) {
    std::fprintf(stderr, "widgetbox_icon: %s\n", message.c_str());
    return code;
}

}  // namespace

int main(int argc, char** argv) {
    std::string set, source, background, out;
    bool haveBackground = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--help" || a == "-h") {
            std::printf("usage: widgetbox_icon --set android|ios|desktop --source <png|svg> "
                        "[--background <#RRGGBB|image>] --out <dir>\n");
            return 0;
        }
        std::string* target = a == "--set" ? &set : a == "--source" ? &source : a == "--background" ? &background
                              : a == "--out" ? &out : nullptr;
        if (!target) return fail("unknown argument '" + a + "'");
        if (i + 1 >= argc) return fail("missing value after " + a);
        *target = argv[++i];
        if (a == "--background") haveBackground = true;
    }
    if (set != "android" && set != "ios" && set != "desktop") return fail("--set must be android, ios or desktop");
    if (source.empty()) return fail("--source is required");
    if (out.empty()) return fail("--out is required");

    std::string error;
    const auto src = wbicon::loadSource(source, error);
    if (!src) return fail(error);
    if (!wbicon::isSquare(*src)) return fail(source + " is not square");

    wbicon::Background bg;
    if (haveBackground) {
        if (!wbicon::parseColor(background, bg.r, bg.g, bg.b)) {
            bg.isColor = false;
            bg.image = wbicon::loadSource(background, error);
            if (!bg.image) return fail("background '" + background + "' is not a #RRGGBB colour or a loadable image (" + error + ")");
        }
    }

    const int largest = set == "android" ? 432 : set == "ios" ? 1024 : 256;
    const int have = wbicon::sourceSize(*src);
    if (have > 0 && have < largest) {
        std::fprintf(stderr, "widgetbox_icon: warning: %s is %d px; the largest %s icon is %d px (upscaled)\n",
                     source.c_str(), have, set.c_str(), largest);
    }

    bool ok = false;
    if (set == "android") ok = wbicon::writeAndroid(*src, bg, out, error);
    else if (set == "ios") ok = wbicon::writeIos(*src, bg, out + "/AppIcon.appiconset", error);
    else ok = wbicon::writeDesktop(*src, out, error);
    if (!ok) return fail(error, 1);
    return 0;
}
