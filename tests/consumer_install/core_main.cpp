// Core-only installed-package consumer: links widgetbox::core and no SDL3.
#include <cstdio>

#include <widgetbox/theme.hpp>

int main() {
    if (!wb::themes::dark()) {
        std::fprintf(stderr, "core consumer: no dark theme\n");
        return 1;
    }
    std::printf("core consumer: ok\n");
    return 0;
}
