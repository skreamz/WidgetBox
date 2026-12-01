// System settings on Windows: "Make text bigger" and "Show animations in Windows". Neither has a
// notification the module can observe (WM_SETTINGCHANGE goes straight to the window procedure):
// the host calls refresh() on focus gained and on returning to the foreground. Host thread only, no callbacks, no threads.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <utility>

#include "native_detail.hpp"

namespace wb::native::detail {
namespace {

// HKCU\Software\Microsoft\Accessibility TextScaleFactor (a DWORD percentage); absent: 100.
unsigned long readTextScalePercent() {
  DWORD value = 0;
  DWORD size = sizeof(value);
  const LSTATUS rc = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor",
                                  RRF_RT_REG_DWORD, nullptr, &value, &size);
  return rc == ERROR_SUCCESS ? static_cast<unsigned long>(value) : 100ul;
}

// Client-area animations off means reduced motion; a failed query reports none.
bool readReducedMotion() {
  BOOL animate = TRUE;
  if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) return false;
  return animate == FALSE;
}

class Win32Settings final : public Source {
public:
  explicit Win32Settings(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}
  void refresh() override {
    shared_->postTextScale(textScaleFromWindowsPercent(readTextScalePercent()));
    shared_->postReducedMotion(readReducedMotion());
  }

private:
  std::shared_ptr<Shared> shared_;
};

}  // namespace

std::unique_ptr<Source> makeSettingsSource(std::shared_ptr<Shared> shared) {
  return std::make_unique<Win32Settings>(std::move(shared));
}

}  // namespace wb::native::detail
