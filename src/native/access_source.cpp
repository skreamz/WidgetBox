// The accessibility source of widgetbox::native (native_detail.hpp): a Source whose bridge hands
// each accessibility flush to the platform's AccessOut. Compiled on every platform; the Platform
// adds one on Android and iOS only.
#include <memory>
#include <span>
#include <utility>

#include <widgetbox/accessibility.hpp>

#include "access_snapshot.hpp"
#include "access_source.hpp"

namespace wb::native::detail {

namespace {

class AccessSource final : public Source {
public:
    AccessSource(Context& ctx, std::shared_ptr<AccessOut> out) : bridge_(ctx, *out), out_(std::move(out)) {}

    void attach(WindowId id, const NativeWindow& nw) override { out_->attach(id, nw); }
    void detach(WindowId id) override { out_->detach(id); }
    AccessibilityBridge* accessibility() override { return &bridge_; }

private:
    class Bridge final : public AccessibilityBridge {
    public:
        Bridge(Context& ctx, AccessOut& out) : ctx_(ctx), out_(out) {}
        void accessibilityEvents(AccessTree& tree, std::span<const AccessEvent> events) override {
            out_.accessibilityEvents(ctx_, tree, events);
        }

    private:
        Context& ctx_;
        AccessOut& out_;
    };
    Bridge bridge_;
    std::shared_ptr<AccessOut> out_;
};

#if defined(WB_NATIVE_IOS_ACCESS) && !defined(WB_NATIVE_IOS_ACCESS_ELEMENTS)
// iOS until access_ios.mm (Task 10): no elements, and no reader state is ever reported.
class IgnoringAccessOut final : public AccessOut {
public:
    void accessibilityEvents(Context&, AccessTree&, std::span<const AccessEvent>) override {}
};
#endif

}  // namespace

std::unique_ptr<Source> makeAccessSource(Context& ctx, std::shared_ptr<AccessOut> out) {
    if (!out) return nullptr;
    return std::make_unique<AccessSource>(ctx, std::move(out));
}

std::unique_ptr<Source> makeAccessSource([[maybe_unused]] Context& ctx, [[maybe_unused]] std::shared_ptr<Shared> shared) {
#if defined(__ANDROID__)
    auto out = std::make_shared<AndroidAccessOut>();
    shared->setAndroidAccess(out);
    return makeAccessSource(ctx, std::shared_ptr<AccessOut>(std::move(out)));
#elif defined(WB_NATIVE_IOS_ACCESS)
    return makeAccessSource(ctx, makeIosAccessOut(std::move(shared)));
#else
    return nullptr;
#endif
}

#if defined(WB_NATIVE_IOS_ACCESS) && !defined(WB_NATIVE_IOS_ACCESS_ELEMENTS)
std::shared_ptr<AccessOut> makeIosAccessOut(std::shared_ptr<Shared>) { return std::make_shared<IgnoringAccessOut>(); }
#endif

}  // namespace wb::native::detail
