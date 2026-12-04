// The accessibility source of widgetbox::native (native_detail.hpp): a Source whose bridge hands
// each accessibility flush to the platform's AccessOut. Compiled on every platform; the Platform
// adds one on Android, iOS, Windows, macOS and Linux.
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
    void refresh() override { out_->refresh(); }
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
// iOS without access_ios.mm (WB_NATIVE_IOS_ACCESS_ELEMENTS): no elements, and no reader state is
// ever reported.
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
    return makeAccessSource(ctx, makeAndroidAccessOut(std::move(shared)));
#elif defined(WB_NATIVE_IOS_ACCESS)
    return makeAccessSource(ctx, makeIosAccessOut(std::move(shared)));
#elif defined(WB_NATIVE_MAC_ACCESS)
    return makeAccessSource(ctx, makeMacAccessOut(std::move(shared)));
#elif defined(_WIN32)
    return makeAccessSource(ctx, makeWin32AccessOut(std::move(shared)));
#elif defined(__linux__)
    return makeAccessSource(ctx, makeAtspiAccessOut(std::move(shared)));
#else
    return nullptr;
#endif
}

#if defined(WB_NATIVE_IOS_ACCESS) && !defined(WB_NATIVE_IOS_ACCESS_ELEMENTS)
std::shared_ptr<AccessOut> makeIosAccessOut(std::shared_ptr<Shared>) { return std::make_shared<IgnoringAccessOut>(); }
#endif

}  // namespace wb::native::detail
