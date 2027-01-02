// TextEdit's input plug-ins and its public edit API (see "Input plug-ins" in text_edit.hpp).

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "text_edit_detail.hpp"

namespace wb {

namespace {

// Counts a running hook kind for its lifetime; safe when the editor dies inside.
struct DepthScope {
    int& depth;
    std::weak_ptr<int> token;
    DepthScope(int& d, std::weak_ptr<int> t) : depth(d), token(std::move(t)) { ++depth; }
    ~DepthScope() {
        if (!token.expired()) --depth;
    }
    DepthScope(const DepthScope&) = delete;
    DepthScope& operator=(const DepthScope&) = delete;
};

}  // namespace

// ---- events -----------------------------------------------------------------------------------

TextEdit::Impl::EventScope::EventScope(Impl& impl) : d(impl), token(impl.alive), outer(impl.eventDepth == 0) {
    if (outer) {
        d.eventRecorded = false;
        d.editedHooksRan = false;
        d.submitPending = false;  // of an event that a throw ended
    }
    ++d.eventDepth;
}

TextEdit::Impl::EventScope::~EventScope() {
    if (token.expired()) return;
    --d.eventDepth;
    if (outer) d.eventRecorded = false;
}

EditMerge TextEdit::Impl::eventMerge(EditMerge merge) const {
    if (eventDepth > 0 && eventRecorded) return EditMerge::Join;
    // Join joins the newest step whatever came after it (a caret jump, an undo group): with no
    // edit of this event before, there is nothing it should join.
    return merge == EditMerge::Join ? EditMerge::Never : merge;
}

// ---- plug-in hooks ----------------------------------------------------------------------------

bool TextEdit::Impl::hasPlugin(const TextEditPlugin& p) const {
    return std::any_of(plugins.begin(), plugins.end(), [&](const PluginEntry& e) { return e.plugin.get() == &p; });
}

template <class F>
bool TextEdit::Impl::offer(F&& call) {
    if (plugins.empty()) return false;
    std::optional<Context::DispatchGuard> guard;  // a hook may remove this editor
    if (Context* c = self.context()) guard.emplace(*c);
    const std::weak_ptr<int> token = alive;
    std::vector<std::shared_ptr<TextEditPlugin>> snapshot;
    snapshot.reserve(plugins.size());
    for (const PluginEntry& e : plugins) snapshot.push_back(e.plugin);
    for (const std::shared_ptr<TextEditPlugin>& p : snapshot) {
        if (!hasPlugin(*p)) continue;  // removed by an earlier hook of this event
        const bool used = call(*p);
        if (token.expired() || used) return true;
    }
    return false;
}

bool TextEdit::Impl::offerKey(const KeyEvent& k, bool& consumed) {
    const std::weak_ptr<int> token = alive;
    consumed = offer([&](TextEditPlugin& p) { return p.keyDown(self, k); });
    return !token.expired();
}

bool TextEdit::Impl::offerText(std::string_view text, bool& consumed) {
    const std::weak_ptr<int> token = alive;
    DepthScope inText(textInputDepth, token);
    consumed = offer([&](TextEditPlugin& p) { return p.textInput(self, text); });
    return !token.expired();
}

bool TextEdit::Impl::offerPress(const PointerEvent& e, TextPosition at, bool& consumed) {
    const std::weak_ptr<int> token = alive;
    consumed = offer([&](TextEditPlugin& p) { return p.pointerDown(self, e, at); });
    return !token.expired();
}

bool TextEdit::Impl::editedHooks() {
    if (!editedPending || editedHooksRan || plugins.empty()) return true;
    editedHooksRan = true;  // their own edits do not call them again
    const std::weak_ptr<int> token = alive;
    offer([&](TextEditPlugin& p) {
        p.edited(self);
        return false;
    });
    if (token.expired()) return false;
    flushSels();
    return true;
}

bool TextEdit::Impl::selectionHooks() {
    const std::weak_ptr<int> token = alive;
    offer([&](TextEditPlugin& p) {
        p.selectionChanged(self);
        return false;
    });
    return !token.expired();
}

// ---- plug-in list -----------------------------------------------------------------------------

TextEdit& TextEdit::addPlugin(std::shared_ptr<TextEditPlugin> plugin, int priority) {
    if (!plugin) throw std::invalid_argument("TextEdit::addPlugin: null plug-in");
    Impl& d = *impl_;
    if (d.hasPlugin(*plugin)) throw std::logic_error("TextEdit::addPlugin: the plug-in is already added");
    std::optional<Context::DispatchGuard> guard;  // attached may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    // After every plug-in of the same or a higher priority (ties in the order added).
    const auto at = std::find_if(d.plugins.begin(), d.plugins.end(),
                                 [&](const Impl::PluginEntry& e) { return e.priority < priority; });
    TextEditPlugin& p = *plugin;
    d.plugins.insert(at, Impl::PluginEntry{std::move(plugin), priority});
    const std::weak_ptr<int> token = d.alive;
    try {
        p.attached(*this);
    } catch (...) {
        // Not added after all (unless a handler removed it already, or the editor).
        if (!token.expired()) {
            const auto it = std::find_if(d.plugins.begin(), d.plugins.end(),
                                         [&](const Impl::PluginEntry& e) { return e.plugin.get() == &p; });
            if (it != d.plugins.end()) d.plugins.erase(it);
        }
        throw;
    }
    return *this;
}

bool TextEdit::removePlugin(const TextEditPlugin& plugin) {
    Impl& d = *impl_;
    const auto it = std::find_if(d.plugins.begin(), d.plugins.end(),
                                 [&](const Impl::PluginEntry& e) { return e.plugin.get() == &plugin; });
    if (it == d.plugins.end()) return false;
    std::optional<Context::DispatchGuard> guard;  // detached may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    const std::shared_ptr<TextEditPlugin> keep = std::move(it->plugin);  // alive through detached
    d.plugins.erase(it);
    keep->detached(*this);
    return true;
}

std::vector<std::shared_ptr<TextEditPlugin>> TextEdit::plugins() const {
    std::vector<std::shared_ptr<TextEditPlugin>> out;
    out.reserve(impl_->plugins.size());
    for (const Impl::PluginEntry& e : impl_->plugins) out.push_back(e.plugin);
    return out;
}

// ---- the edit API -----------------------------------------------------------------------------

std::vector<TextRange> TextEdit::applyEdits(std::vector<TextReplace> edits, std::vector<TextSelection> selectionsAfter,
                                            EditMerge merge) {
    Impl& d = *impl_;
    d.flushSels();
    if (d.readOnly) return {};
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    const bool inEvent = d.eventDepth > 0;
    // Inside an input event (a plug-in's completion, say) it is input: the gate applies, as a
    // structured edit (atomic: never filtered or trimmed, so selectionsAfter stays right).
    if (d.gate(edits, true) == detail::GateResult::Refused) return {};
    const std::shared_ptr<TextDocument> keep = d.doc;  // a handler may replace it (setDocument)
    const std::weak_ptr<int> token = d.alive;
    const std::uint64_t revision = d.doc->revision();
    EditOptions options;
    options.merge = d.eventMerge(merge);
    options.selectionsBefore = d.sels;
    std::vector<TextRange> inserted;
    d.editTrace.clear();
    d.removedRows.clear();
    for (const TextReplace& r : edits)
        if (r.text.empty() && r.range.start != r.range.end)
            d.prepareRemoval(std::min(r.range.start, r.range.end).line);
    {
        // The selections follow the changes in one pass at the end (also when a handler's
        // exception unwinds it); an edit by code leaves a caret at an insertion point before it.
        const bool batch = std::exchange(d.batchSels, true);
        struct Restore {
            Impl& d;
            std::weak_ptr<int> token;
            bool batch;
            ~Restore() {
                if (token.expired()) return;
                d.batchSels = batch;
                d.flushSels();
            }
        } restore{d, token, batch};
        inserted = d.doc->applyEdits(edits, options);
    }
    if (token.expired()) return inserted;
    if (d.doc != keep) {
        if (inEvent) d.editedPending = true;
        return inserted;
    }
    if (d.doc->revision() == revision) return inserted;
    d.noteRecorded();
    std::vector<std::uint8_t> sides;
    if (selectionsAfter.empty()) {
        sides = d.trailing;
    } else {
        d.abandonComposition();
        d.selQueue.clear();
        d.primary = std::min(d.primary, selectionsAfter.size() - 1);
        d.sels = std::move(selectionsAfter);
    }
    d.sticky.assign(d.sels.size(), Impl::kUnset);
    d.sidesAfterEdit(sides);
    d.normalize();
    d.doc->setUndoSelectionsAfter(d.sels);
    if (inEvent) {
        d.revealInstant();
        d.revealTyped(inserted);
        d.editedPending = true;
    }
    d.restartBlink();
    invalidatePaint();
    return inserted;
}

void TextEdit::insertText(std::string_view text, EditMerge merge) {
    Impl& d = *impl_;
    d.flushSels();
    if (d.readOnly) return;
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    const bool inEvent = d.eventDepth > 0;
    const bool pending = d.editedPending;
    const std::weak_ptr<int> token = d.alive;
    d.typeText(text, merge);
    // By code (outside an event) it emits nothing, so nothing is owed.
    if (!inEvent && !token.expired()) d.editedPending = pending;
}

void TextEdit::typeText(std::string_view text) {
    Impl& d = *impl_;
    if (d.textInputDepth > 0) throw std::logic_error("TextEdit::typeText called from a textInput hook");
    std::optional<Context::DispatchGuard> guard;  // a hook or handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    d.runEvent(false, [&] { d.typePublic(text); });
}

void TextEdit::runAsInputEvent(const std::function<void()>& fn) {
    if (!fn) return;
    std::optional<Context::DispatchGuard> guard;  // fn may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->runEvent(true, [&] { fn(); });
}

}  // namespace wb
