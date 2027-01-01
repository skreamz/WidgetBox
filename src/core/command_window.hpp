#pragma once
// Context::commandWindow() while a command's updater and handler, or a binding's handler, runs
// (internal, not installed).
#include <utility>

#include "widgetbox/context.hpp"

namespace wb::detail {

// One inside another: the inner one's window holds until it ends. Inside a dispatch scope, so that
// neither window is destroyed meanwhile.
class CommandWindowScope {
public:
    CommandWindowScope(Context* c, Window* from) : ctx_(c) {
        if (ctx_) before_ = std::exchange(ctx_->commandWindow_, from);
    }
    ~CommandWindowScope() {
        if (ctx_) ctx_->commandWindow_ = before_;
    }
    CommandWindowScope(const CommandWindowScope&) = delete;
    CommandWindowScope& operator=(const CommandWindowScope&) = delete;

private:
    Context* ctx_;
    Window* before_ = nullptr;
};

}  // namespace wb::detail
