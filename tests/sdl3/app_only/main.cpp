// A program that knows nothing of the App but its public header: AppOptions::renderer returns a type
// that is only declared there, and AppOptions stays an aggregate.
#include <widgetbox/app.hpp>

#include <cstdio>
#include <type_traits>
#include <utility>

static_assert(std::is_aggregate_v<wb::AppOptions>);
static_assert(std::is_copy_constructible_v<wb::AppOptions> && std::is_copy_assignable_v<wb::AppOptions>);

namespace {

using Factory = decltype(wb::AppOptions::renderer);

// Passed on without knowing the type.
wb::AppOptions with(wb::AppOptions options, const Factory& factory) {
  options.renderer = factory;
  return options;
}

}  // namespace

int main(int argc, char**) {
  const wb::AppOptions positional{"Title", {320, 200}, false, true};
  const wb::AppOptions designated{.title = "Title", .size{320, 200}, .installText = false, .headless = true,
                                  .nativeFileDialogs = true};
  wb::AppOptions copy = positional;
  copy = designated;
  wb::AppOptions moved = std::move(copy);
  std::swap(copy, moved);
  copy = with(positional, moved.renderer);
  if (copy.renderer || copy.title != "Title" || !copy.headless) return 1;
  copy.renderer = nullptr;
  if (argc > 1) return 0;
  wb::App app(copy);
  for (int i = 0; i < 3; ++i) app.iterate(false);
  if (app.frameCount() == 0 || app.renderer()) {
    std::fprintf(stderr, "no frame, or a renderer\n");
    return 1;
  }
  return 0;
}
