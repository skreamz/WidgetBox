#include "core/screens/loading_screen.hpp"

namespace game {

LoadingScreen::LoadingScreen() {
    setTag("panel");
    add<wb::Spacer>().layout().stretch = 1;
    auto& title = add<wb::Label>("Loading");
    title.layout().crossAlign = wb::Align::Center;
    subject_ = &add<wb::Label>("");
    subject_->layout().crossAlign = wb::Align::Center;
    add<wb::Spacer>(16);
    bar_ = &add<wb::ProgressBar>();
    bar_->layout().crossAlign = wb::Align::Center;
    bar_->layout().minSize = {360, 0};
    add<wb::Spacer>().layout().stretch = 1;
}

void LoadingScreen::setSubject(const std::string& text) { subject_->setText(text); }

void LoadingScreen::setProgress(float fraction) { bar_->setValue(fraction); }

}  // namespace game
