#include "widgetbox/undo.hpp"

#include <exception>
#include <stdexcept>
#include <typeinfo>
#include <utility>

namespace wb {

namespace {

class LambdaCommand final : public UndoCommand {
public:
    LambdaCommand(std::string label, std::function<void()> redo, std::function<void()> undo,
                  int mergeId)
        : label_(std::move(label)), redo_(std::move(redo)), undo_(std::move(undo)),
          mergeId_(mergeId) {}
    void redo() override { if (redo_) redo_(); }
    void undo() override { if (undo_) undo_(); }
    std::string label() const override { return label_; }
    int mergeId() const override { return mergeId_; }
    bool mergeWith(const UndoCommand& next) override {
        auto* o = dynamic_cast<const LambdaCommand*>(&next);
        if (!o) return false;
        redo_ = o->redo_;  // keep our undo, take the latest redo
        label_ = o->label_;
        return true;
    }

private:
    std::string label_;
    std::function<void()> redo_, undo_;
    int mergeId_;
};

}  // namespace

class UndoStack::Macro final : public UndoCommand {
public:
    Macro(std::string label, std::uint64_t macroId) : id(macroId), label_(std::move(label)) {}
    void redo() override {
        std::size_t i = 0;
        try {
            for (; i < children.size(); ++i) children[i]->redo();
        } catch (...) {
            // Revert the children that were applied, newest first.
            for (std::size_t j = i; j-- > 0;) {
                try { children[j]->undo(); } catch (...) {}
            }
            throw;
        }
    }
    void undo() override {
        std::size_t i = children.size();
        try {
            while (i > 0) {
                children[i - 1]->undo();
                --i;
            }
        } catch (...) {
            // Children i..n-1 were reverted: apply them again, oldest first.
            for (std::size_t j = i; j < children.size(); ++j) {
                try { children[j]->redo(); } catch (...) {}
            }
            throw;
        }
    }
    std::string label() const override { return label_; }

    std::vector<std::unique_ptr<UndoCommand>> children;
    const std::uint64_t id;

private:
    std::string label_;
};

struct UndoStack::Guard {
    explicit Guard(UndoStack& s) : s_(s) {
        if (s.busy_ > 0)
            throw std::logic_error("wb::UndoStack: modified from inside an undo or redo handler");
        ++s.busy_;
    }
    ~Guard() { release(); }
    // Ends the guarded section early so signals are emitted with the stack usable.
    void release() {
        if (held_) --s_.busy_;
        held_ = false;
    }
    UndoStack& s_;
    bool held_ = true;
};

UndoStack::UndoStack() : alive_(std::make_shared<bool>(true)) {}

UndoStack::~UndoStack() {
    if (busy_ > 0) std::terminate();  // destroyed from inside a redo/undo
    destroyed.emit();
    destroyed_.emit();
}

bool UndoStack::macroDirty() const {
    for (const auto& m : macros_)
        if (!m->children.empty()) return true;
    return false;
}

bool UndoStack::isClean() const {
    return clean_ && *clean_ == index_ && !macroDirty();
}

void UndoStack::finish(bool wasClean, bool didChange) {
    // A handler may destroy the stack: look at nothing of it afterwards.
    std::weak_ptr<bool> alive = alive_;
    if (didChange) changed.emit();
    if (alive.expired()) return;
    const bool now = isClean();
    if (now != wasClean) cleanChanged.emit(now);
}

bool UndoStack::canUndo() const { return index_ > 0; }
bool UndoStack::canRedo() const { return index_ < entries_.size(); }

std::string UndoStack::undoLabel() const {
    return index_ > 0 ? entries_[index_ - 1]->label() : std::string{};
}
std::string UndoStack::redoLabel() const {
    return index_ < entries_.size() ? entries_[index_]->label() : std::string{};
}

void UndoStack::enforceLimit() {
    if (limit_ == 0) return;
    while (entries_.size() > limit_) {
        if (index_ > 0) {
            entries_.erase(entries_.begin());
            --index_;
            if (clean_) {
                if (*clean_ == 0) clean_.reset();
                else --*clean_;
            }
        } else {
            entries_.pop_back();
            if (clean_ && *clean_ > entries_.size()) clean_.reset();
        }
    }
}

// Adds an already applied command as a new entry (or merges it into the top one).
void UndoStack::append(std::unique_ptr<UndoCommand> c) {
    entries_.resize(index_);  // discard the redo tail
    if (clean_ && *clean_ > index_) clean_.reset();
    const int id = c->mergeId();
    const bool cleanTop = clean_ && *clean_ == index_;
    if (id != -1 && index_ > 0 && !cleanTop && entries_.back()->mergeId() == id) {
        // Merging is an optimisation: when it throws, keep the edit as its own entry so it
        // stays undoable.
        bool merged = false;
        try {
            merged = entries_.back()->mergeWith(*c);
        } catch (...) {
        }
        if (merged) return;
    }
    entries_.push_back(std::move(c));
    ++index_;
    enforceLimit();
}

void UndoStack::push(std::unique_ptr<UndoCommand> c) {
    if (!c) return;
    Guard g(*this);
    const bool wasClean = isClean();
    c->redo();  // a throw leaves the stack untouched
    if (!macros_.empty()) {
        macros_.back()->children.push_back(std::move(c));
    } else {
        append(std::move(c));
    }
    g.release();  // emit with the stack usable
    finish(wasClean, true);
}

void UndoStack::push(std::string label, std::function<void()> redo, std::function<void()> undo,
                     int mergeId) {
    push(std::make_unique<LambdaCommand>(std::move(label), std::move(redo), std::move(undo),
                                         mergeId));
}

void UndoStack::undo() {
    Guard g(*this);
    if (!macros_.empty())
        throw std::logic_error("wb::UndoStack::undo: called inside an open macro");
    if (index_ == 0) return;
    const bool wasClean = isClean();
    entries_[index_ - 1]->undo();
    --index_;
    ++revision_;
    g.release();
    finish(wasClean, true);
}

void UndoStack::redo() {
    Guard g(*this);
    if (!macros_.empty())
        throw std::logic_error("wb::UndoStack::redo: called inside an open macro");
    if (index_ >= entries_.size()) return;
    const bool wasClean = isClean();
    entries_[index_]->redo();
    ++index_;
    ++revision_;
    g.release();
    finish(wasClean, true);
}

void UndoStack::setLimit(std::size_t n) {
    Guard g(*this);
    limit_ = n;
    const bool wasClean = isClean();
    const std::size_t before = entries_.size();
    enforceLimit();
    if (entries_.size() != before) {
        g.release();
        finish(wasClean, true);
    }
}

void UndoStack::clear() {
    Guard g(*this);
    if (!macros_.empty())
        throw std::logic_error("wb::UndoStack::clear: called inside an open macro");
    const bool wasClean = isClean();
    entries_.clear();
    index_ = 0;
    clean_ = 0;
    ++revision_;
    g.release();
    finish(wasClean, true);
}

void UndoStack::setClean() {
    Guard g(*this);
    if (!macros_.empty())
        throw std::logic_error("wb::UndoStack::setClean: called inside an open macro");
    const bool wasClean = isClean();
    clean_ = index_;
    g.release();
    finish(wasClean, false);
}

void UndoStack::beginMacro(std::string label) {
    Guard g(*this);
    const bool wasClean = isClean();
    macros_.push_back(std::make_unique<Macro>(std::move(label), nextMacroId_++));
    g.release();
    finish(wasClean, true);
}

void UndoStack::endMacro() {
    Guard g(*this);
    if (macros_.empty())
        throw std::logic_error("wb::UndoStack::endMacro: no macro is open");
    const bool wasClean = isClean();
    auto m = std::move(macros_.back());
    macros_.pop_back();
    if (!m->children.empty()) {
        if (!macros_.empty()) macros_.back()->children.push_back(std::move(m));
        else append(std::move(m));
    }
    g.release();
    finish(wasClean, true);
}

UndoStack::MacroGuard UndoStack::macro(std::string label) {
    beginMacro(std::move(label));
    return MacroGuard(*this, macros_.size(), macros_.back()->id);
}

UndoStack::MacroGuard::MacroGuard(UndoStack& s, std::size_t depth, std::uint64_t id)
    : s_(&s), alive_(s.alive_), depth_(depth), id_(id) {}

UndoStack::MacroGuard::~MacroGuard() {
    if (!s_ || alive_.expired()) return;
    if (s_->macros_.size() != depth_ || s_->macros_.back()->id != id_) return;
    try {
        s_->endMacro();
    } catch (...) {
    }
}

// ---- binding ----

namespace detail {
struct UndoBindingAccess {
    static std::weak_ptr<void>& owner(Command& c) { return c.undoOwner_; }
};
}  // namespace detail

// Each command remembers the binding that owns it (Command::undoOwner_). Only the owner reacts
// to the stack and to the command's trigger; a newer binding takes ownership and an older one
// goes inert. The owner's prefixes are the labels captured by the first binding of the pair.
struct UndoBinding::State {
    using Access = detail::UndoBindingAccess;

    UndoStack* stack = nullptr;
    std::weak_ptr<bool> alive;
    std::weak_ptr<Command> undo, redo;
    std::string undoPrefix, redoPrefix;
    std::weak_ptr<State> self;  // compared by owner, so it still identifies this in ~State

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    // The active binding leaves its commands disabled with their bind-time labels. A handler
    // of the commands' `changed` that throws here is swallowed (this runs in destructors); each
    // command is released on its own, so one throwing handler does not skip the other.
    ~State() {
        try {
            release(undo.lock(), undoPrefix);
        } catch (...) {
        }
        try {
            release(redo.lock(), redoPrefix);
        } catch (...) {
        }
    }

    bool owns(Command& c) const {
        const std::weak_ptr<void>& o = Access::owner(c);
        return !o.owner_before(self) && !self.owner_before(o);
    }
    void release(const std::shared_ptr<Command>& c, const std::string& prefix) {
        if (!c || !owns(*c)) return;
        Access::owner(*c).reset();
        reset(*c, prefix);
    }
    // The bind-time label, then disabled. Each is set even when a `changed` handler of the
    // other throws (Command emits `changed` after storing the value); the first error is
    // rethrown afterwards.
    static void reset(Command& c, const std::string& prefix) {
        std::exception_ptr error;
        try {
            c.setLabel(prefix);
        } catch (...) {
            error = std::current_exception();
        }
        try {
            c.setEnabled(false);
        } catch (...) {
            if (!error) error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }
    // The bind-time label: carried forward from the binding that owns c, else c's label.
    static std::string baseLabel(Command& c) {
        if (auto o = std::static_pointer_cast<State>(Access::owner(c).lock())) {
            if (o->undo.lock().get() == &c) return o->undoPrefix;
            if (o->redo.lock().get() == &c) return o->redoPrefix;
        }
        return c.label();
    }

    static std::string label(const std::string& prefix, const std::string& what) {
        std::string out = prefix;
        if (what.empty()) return out;
        out += ' ';
        for (char c : what) {
            out += c;
            if (c == '&') out += '&';
        }
        return out;
    }
    bool live() const { return !alive.expired(); }
    // c when this binding still owns it, else null.
    std::shared_ptr<Command> owned(const std::weak_ptr<Command>& w) const {
        auto c = w.lock();
        return c && owns(*c) ? c : nullptr;
    }
    void refresh() {
        if (!live()) return;
        const bool open = stack->inMacro();
        if (auto c = owned(undo)) {
            c->setEnabled(stack->canUndo() && !open);
            c->setLabel(label(undoPrefix, stack->undoLabel()));
        }
        if (auto c = owned(redo)) {
            c->setEnabled(stack->canRedo() && !open);
            c->setLabel(label(redoPrefix, stack->redoLabel()));
        }
    }
};

void UndoBinding::setLabels(std::string undo, std::string redo) {
    const std::shared_ptr<State> st = state_;  // a `changed` handler may end this binding
    if (!st) return;
    // Both before a handler runs: one may change the stack, or bind the commands again.
    if (st->owned(st->undo)) st->undoPrefix = std::move(undo);
    if (st->owned(st->redo)) st->redoPrefix = std::move(redo);
    std::exception_ptr error;
    const auto show = [&](const std::weak_ptr<Command>& command, const std::string& prefix, bool isUndo) {
        const auto c = st->owned(command);
        if (!c) return;
        try {
            // Without its stack a command shows the words alone.
            if (!st->live()) c->setLabel(prefix);
            else c->setLabel(State::label(prefix, isUndo ? st->stack->undoLabel() : st->stack->redoLabel()));
        } catch (...) {
            if (!error) error = std::current_exception();
        }
    };
    show(st->undo, st->undoPrefix, true);
    show(st->redo, st->redoPrefix, false);
    if (error) std::rethrow_exception(error);
}

UndoBinding bindUndoCommands(UndoStack& s, Command& undo, Command& redo) {
    using Access = detail::UndoBindingAccess;
    UndoBinding b;
    auto st = std::make_shared<UndoBinding::State>();
    st->self = st;
    st->stack = &s;
    st->alive = s.alive_;
    st->undo = undo.weak_from_this();
    st->redo = redo.weak_from_this();
    st->undoPrefix = UndoBinding::State::baseLabel(undo);
    st->redoPrefix = UndoBinding::State::baseLabel(redo);
    // Take ownership: an earlier binding of these commands goes inert.
    Access::owner(undo) = st;
    Access::owner(redo) = st;
    b.state_ = st;
    std::weak_ptr<UndoBinding::State> w = st;

    b.conns_.emplace_back(s.changed.connect([w] {
        if (auto p = w.lock()) p->refresh();
    }));
    b.conns_.emplace_back(undo.triggered.connect([w] {
        auto p = w.lock();
        if (!p || !p->owned(p->undo)) return;
        if (p->live() && p->stack->canUndo() && !p->stack->inMacro()) p->stack->undo();
    }));
    b.conns_.emplace_back(redo.triggered.connect([w] {
        auto p = w.lock();
        if (!p || !p->owned(p->redo)) return;
        if (p->live() && p->stack->canRedo() && !p->stack->inMacro()) p->stack->redo();
    }));
    // The stack is going away: leave the commands disabled with their original labels.
    b.conns_.emplace_back(s.destroyed_.connect([w] {
        auto p = w.lock();
        if (!p) return;
        // The stack's destructor cannot report a handler's error: each command on its own.
        if (auto c = p->owned(p->undo)) {
            try {
                UndoBinding::State::reset(*c, p->undoPrefix);
            } catch (...) {
            }
        }
        if (auto c = p->owned(p->redo)) {
            try {
                UndoBinding::State::reset(*c, p->redoPrefix);
            } catch (...) {
            }
        }
    }));
    // A command removed from its registry is dropped, with its bind-time label back (so a later
    // binding of it does not stack prefixes); its enabled state is left as it was.
    b.conns_.emplace_back(undo.removed.connect([w] {
        auto p = w.lock();
        if (!p) return;
        auto c = p->owned(p->undo);
        p->undo.reset();
        if (c) {
            Access::owner(*c).reset();
            c->setLabel(p->undoPrefix);
        }
    }));
    b.conns_.emplace_back(redo.removed.connect([w] {
        auto p = w.lock();
        if (!p) return;
        auto c = p->owned(p->redo);
        p->redo.reset();
        if (c) {
            Access::owner(*c).reset();
            c->setLabel(p->redoPrefix);
        }
    }));
    st->refresh();
    return b;
}

}  // namespace wb
