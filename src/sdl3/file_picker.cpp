#include "file_picker.hpp"

#include <SDL3/SDL.h>

#include <utility>

#include "widgetbox/context.hpp"

namespace wb::sdl3 {

namespace {

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

}  // namespace

std::vector<std::string> pickerExtensions(const std::vector<FileFilter>& filters, std::size_t index) {
  std::vector<std::string> out;
  if (index >= filters.size()) return out;
  for (const std::string& pattern : filters[index].patterns) {
    if (pattern == "*" || pattern == "*.*") return {};
    if (pattern.size() < 3 || pattern[0] != '*' || pattern[1] != '.') continue;
    std::string ext;
    ext.reserve(pattern.size() - 2);
    for (std::size_t i = 2; i < pattern.size(); ++i) ext += lowerAscii(pattern[i]);
    out.push_back(std::move(ext));
  }
  return out;
}

std::string sdlFilterPattern(const FileFilter& filter) {
  const std::vector<std::string> exts = pickerExtensions({filter}, 0);
  if (exts.empty()) return "*";
  std::string out;
  for (const std::string& ext : exts) {
    if (!out.empty()) out += ';';
    out += ext;
  }
  return out;
}

namespace detail {

bool ContextLink::post(std::function<void()> job) {
  const std::lock_guard lock(mutex_);
  if (!ctx_) return false;
  ctx_->post(std::move(job));
  return true;
}

void ContextLink::detach() {
  const std::lock_guard lock(mutex_);
  ctx_ = nullptr;
}

#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
namespace {

// The phone picker until the platform's own lands: it declines, so the WidgetBox dialog opens.
class DecliningPicker final : public PickerImpl {
public:
  bool start(const FileDialogOptions&, Finish) override { return false; }
};

}  // namespace

std::unique_ptr<PickerImpl> makeSystemPicker() { return std::make_unique<DecliningPicker>(); }
#else
std::unique_ptr<PickerImpl> makeSystemPicker() { return nullptr; }
#endif

}  // namespace detail
}  // namespace wb::sdl3
