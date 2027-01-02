#pragma once

// An AccessibilityBridge that records every event it is handed (the text copied, as the views
// are valid only during the call). Used by the accessibility tree's tests and the example walk.

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb::test {

struct RecordingAccessBridge : AccessibilityBridge {
    struct Recorded {
        AccessEvent::Kind kind;
        WindowId window{};
        AccessNodeId node{};
        std::string text;
        AccessLive live = AccessLive::Off;
    };
    std::vector<Recorded> events;
    int calls = 0;  // accessibilityEvents calls
    // Runs inside each call, after the events are recorded (reads the tree while it is valid).
    std::function<void(AccessTree&, std::span<const AccessEvent>)> onEvents;

    void accessibilityEvents(AccessTree& tree, std::span<const AccessEvent> batch) override {
        ++calls;
        for (const AccessEvent& e : batch)
            events.push_back({e.kind, e.window, e.node, std::string(e.text), e.live});
        if (onEvents) onEvents(tree, batch);
    }
    int count(AccessEvent::Kind k) const {
        int n = 0;
        for (const Recorded& r : events)
            if (r.kind == k) ++n;
        return n;
    }
    int count(AccessEvent::Kind k, AccessNodeId node) const {
        int n = 0;
        for (const Recorded& r : events)
            if (r.kind == k && r.node == node) ++n;
        return n;
    }
    // The last event of kind k, or null.
    const Recorded* last(AccessEvent::Kind k) const {
        for (std::size_t i = events.size(); i-- > 0;)
            if (events[i].kind == k) return &events[i];
        return nullptr;
    }
    void clear() {
        events.clear();
        calls = 0;
    }
};

// A screen reader sets w's text: the request and the update that runs it. False when the node takes
// no request. The context has no bridge before and after.
inline bool readerSetsText(Context& ctx, const Widget& w, std::string text) {
    RecordingAccessBridge bridge;
    ctx.setAccessibilityBridge(&bridge);
    ctx.setScreenReaderActive(true);
    ctx.update(0);
    AccessArgs args;
    args.text = std::move(text);
    const bool sent = ctx.requestAccessibilityAction(AccessNodeId{w.serial(), 0}, AccessAction::SetText, args);
    ctx.update(0);
    ctx.setScreenReaderActive(false);
    ctx.setAccessibilityBridge(nullptr);
    return sent;
}

}  // namespace wb::test
