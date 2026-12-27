// PropertyGrid: edit transactions (PropertyEditorContext) and their undo entries (the grid's
// UndoStack, history moves while an edit is open).
#include <algorithm>
#include <any>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "property_grid_internal.hpp"
#include "widgetbox/undo.hpp"

namespace wb {

namespace {

using Scope = detail::PropertyScope;
constexpr auto valueIndex = detail::propertyValueIndex;

}  // namespace

// ---- PropertyEditorContext ----

PropertyEditorContext::PropertyEditorContext(PropertyGrid& grid, std::vector<std::string> path,
                                             std::shared_ptr<const PropertyDesc> desc)
    : grid_(&grid), gridAlive_(grid.alive_), path_(std::move(path)), desc_(std::move(desc)) {}

PropertyEditorContext::~PropertyEditorContext() {
    *alive_ = false;
    if (*gridAlive_ && grid_->openEdit_ == this) {
        grid_->openEdit_ = nullptr;
        if (open_) grid_->endEditAtTeardown(*this);
    }
}

std::size_t PropertyEditorContext::objectCount() const {
    return *gridAlive_ && grid_->set_ ? grid_->set_->objects : 0;
}

PropertyValue PropertyEditorContext::value(std::size_t object) const {
    return object < values_.size() ? values_[object] : PropertyValue{};
}

bool PropertyEditorContext::readOnly() const {
    return orphaned_ || !*gridAlive_ || grid_->inTeardownHook_ || !desc_->set || desc_->meta.readOnly ||
           grid_->readOnly_ || objectCount() == 0;
}

bool PropertyEditorContext::lost(const PropertyEditorContext* c, const std::shared_ptr<bool>& self) {
    if (!*self || !*c->gridAlive_) return true;
    if (PropertyGrid::lost(c->grid_, c->gridAlive_)) {
        // Removed from a hook of this edit: its teardown runs no further hook.
        if (c->open_) c->grid_->removedByHook_ = true;
        return true;
    }
    return c->orphaned_;
}

std::string PropertyEditorContext::label() const { return grid_->labelOf(*desc_); }

void PropertyEditorContext::begin() {
    // An explicit begin with no edit open starts a new gesture: the rest of an earlier session
    // ignored after a setter error (or a history move) is over. A custom editor may run a whole
    // gesture (begin, preview, commit) in one handler, so its commit never ran after the throw.
    if (!open_) {
        detached_ = false;
        closedInBegin_ = false;
    }
    beginWith(detail::propertyEditLabel(*grid_, StringId::PropertyUndoEdit, label()));
}

bool PropertyEditorContext::beginWith(std::string label) {
    if (open_) return true;
    closedInBegin_ = false;
    if (detached_ || readOnly()) return false;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    // Text typed in another row and owed by its blur goes first.
    if (!grid_->flushOwedCommits(this) || lost(this, self)) return false;
    if (open_) return true;
    if (grid_->openEdit_ && grid_->openEdit_ != this) {
        grid_->commitOpenEdit();
        if (lost(this, self)) return false;
        if (open_) return true;
        if (readOnly()) return false;
    }
    // The snapshots, read fresh (the host may have changed values since the last refresh).
    const std::shared_ptr<const PropertyDesc> d = desc_;
    const std::size_t n = objectCount();
    std::vector<PropertyValue> before(n);
    if (d->get) {
        const std::size_t want = valueIndex(d->type);
        for (std::size_t o = 0; o < n; ++o) {
            try {
                PropertyValue v = d->get(o);
                if (v.index() == want) before[o] = std::move(v);
            } catch (...) {
                // Not restorable: left as monostate.
            }
            if (lost(this, self)) return false;
            if (open_) return true;  // a getter began this edit itself
            if (desc_ != d) return false;  // a getter replaced the set: these snapshots are stale
        }
    }
    before_ = std::move(before);
    after_.assign(before_.size(), PropertyValue{});
    setRan_ = false;
    begunEmitted_ = false;
    edit_ = PropertyEdit{PropertyEdit::Kind::Value, path_, std::move(label)};
    open_ = true;
    grid_->openEdit_ = this;
    const std::shared_ptr<const PropertySet> set = grid_->set_;  // keeps beginEdit alive while it runs
    const PropertyEdit edit = edit_;
    if (set && set->beginEdit) {
        try {
            set->beginEdit(edit);
        } catch (...) {
            // Not begun: closed without hooks, and the rest of the editor's session is ignored
            // (one gesture throws once).
            if (!lost(this, self)) {
                if (open_) {
                    open_ = false;
                    if (grid_->openEdit_ == this) grid_->openEdit_ = nullptr;
                }
                detached_ = true;
            }
            throw;
        }
        if (lost(this, self)) return false;
        if (!open_) {  // ended by a re-entrant call (setProperties): the session's next value is dropped
            closedInBegin_ = true;
            return false;
        }
    }
    begunEmitted_ = true;
    grid_->editBegun.emit(edit);
    if (lost(this, self)) return false;
    return open_;
}

void PropertyEditorContext::preview(const PropertyValue& v) {
    write([&v](std::size_t) { return v; });
}

void PropertyEditorContext::previewEach(
    const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn) {
    write([this, &fn](std::size_t o) { return fn(o < before_.size() ? before_[o] : PropertyValue{}, o); });
}

bool PropertyEditorContext::accepts(const std::vector<PropertyValue>& values) {
    const std::shared_ptr<const PropertyDesc> d = desc_;  // keeps the validator alive while it runs
    const std::shared_ptr<bool> self = alive_;
    std::optional<std::string> refusal;
    if (d->meta.validate) {
        const std::size_t want = valueIndex(d->type);
        // Once per value: objects given an equal value share one answer.
        std::vector<const PropertyValue*> asked;
        for (const PropertyValue& v : values) {
            if (v.index() != want) continue;
            if (std::any_of(asked.begin(), asked.end(),
                            [&](const PropertyValue* a) { return propertyValuesEqual(*d, *a, v); }))
                continue;
            asked.push_back(&v);
            std::optional<std::string> r = d->meta.validate(v);
            if (lost(this, self)) return false;
            if (r && !r->empty()) {
                refusal = std::move(r);
                break;
            }
        }
    }
    const bool ok = !refusal;
    setRefusal(std::move(refusal));
    return ok;
}

void PropertyEditorContext::setRefusal(std::optional<std::string> message) {
    // A refusal is shown again even with the same message: another writer (a DateField's own
    // successful commit) may have cleared it from the editor since.
    if (!message && !refusal_) return;
    refusal_ = std::move(message);
    if (*gridAlive_ && !orphaned_) grid_->showRefusal(*this);
}

void PropertyEditorContext::fail(std::exception_ptr error, const std::shared_ptr<bool>& self) {
    if (lost(this, self)) std::rethrow_exception(error);
    setRefusal(std::nullopt);  // the edit ends: what was refused before goes with it
    // The edit ends restored; the rest of the editor's session is ignored.
    if (open_) {
        try {
            finish(End::Cancel);
        } catch (...) {
            // The first error is the one reported.
        }
    }
    if (!lost(this, self)) detached_ = true;
    std::rethrow_exception(error);
}

void PropertyEditorContext::write(const std::function<PropertyValue(std::size_t)>& value, bool checked) {
    if (detached_ || readOnly()) return;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    if (!open_) {
        // The value of a session whose edit ended while it began is dropped; the next one begins anew.
        if (std::exchange(closedInBegin_, false)) return;
        if (!beginWith(detail::propertyEditLabel(*grid_, StringId::PropertyUndoEdit, label()))) {
            if (!lost(this, self)) closedInBegin_ = false;
            return;
        }
    }
    if (lost(this, self) || !open_) return;
    const std::shared_ptr<const PropertyDesc> d = desc_;  // keeps the setter alive while it runs
    const std::size_t n = std::min(objectCount(), before_.size());
    std::vector<PropertyValue> values(n);
    for (std::size_t o = 0; o < n; ++o) {
        values[o] = value(o);  // user code (previewEach)
        if (lost(this, self) || !open_) return;
    }
    // Validated before any object's set: a refused value is set on none.
    if (!checked) {
        bool ok = false;
        try {
            ok = accepts(values);
        } catch (...) {
            fail(std::current_exception(), self);
        }
        if (!ok || lost(this, self) || !open_) return;
    }
    for (std::size_t o = 0; o < n; ++o) {
        if (!open_) return;  // ended by user code
        PropertyValue& v = values[o];
        if (v.index() != valueIndex(d->type)) continue;  // only the type's alternative is written
        try {
            setRan_ = true;
            // Recorded first: a setter that ends the edit itself (setProperties) pushes it.
            if (o < after_.size()) after_[o] = v;
            d->set(o, v);
        } catch (...) {
            fail(std::current_exception(), self);
        }
        if (lost(this, self)) return;
    }
}

void PropertyEditorContext::commit() {
    closedInBegin_ = false;
    if (detached_) {
        detached_ = false;
        const Scope scope(*grid_);
        grid_->refreshAll();
        return;
    }
    if (open_) finish(commitEnd());
}

void PropertyEditorContext::cancel() {
    closedInBegin_ = false;
    setRefusal(std::nullopt);
    if (detached_) {
        detached_ = false;
        const Scope scope(*grid_);
        grid_->refreshAll();
        return;
    }
    if (open_) finish(End::Cancel);
}

void PropertyEditorContext::apply(const PropertyValue& v) {
    applyWith(v, detail::propertyEditLabel(*grid_, StringId::PropertyUndoEdit, label()));
}

void PropertyEditorContext::applyWith(const PropertyValue& v, std::string label) {
    if (readOnly()) return;
    detached_ = false;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    // Asked before the edit begins: a refused value begins none.
    bool ok = false;
    try {
        ok = accepts({v});
    } catch (...) {
        fail(std::current_exception(), self);
    }
    if (!ok || lost(this, self)) return;
    if (!beginWith(std::move(label))) return;
    write([&v](std::size_t) { return v; }, true);
    if (lost(this, self)) return;
    if (open_) finish(End::Commit);
}

void PropertyEditorContext::applyEach(
    const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn) {
    if (readOnly()) return;
    detached_ = false;
    const std::shared_ptr<bool> self = alive_;
    const Scope scope(*grid_);
    if (!beginWith(detail::propertyEditLabel(*grid_, StringId::PropertyUndoEdit, label()))) return;
    previewEach(fn);
    if (lost(this, self)) return;
    if (open_) finish(commitEnd());
}

void PropertyEditorContext::endForHistory() {
    if (!open_) return;
    // The editor's session goes on: it is ignored until the editor ends it.
    detached_ = true;
    closedInBegin_ = false;
    try {
        finish(End::History);
    } catch (...) {
        // The history wins: a throwing endEdit cannot stop it.
    }
}

void PropertyEditorContext::finish(End how) {
    const bool committed = how == End::Commit;
    // Copies: in no window, user code that drops the row or deletes the grid deletes this at once.
    PropertyGrid* const grid = grid_;
    const std::shared_ptr<bool> gridAlive = gridAlive_;
    const Scope scope(*grid);
    open_ = false;
    if (grid->openEdit_ == this) grid->openEdit_ = nullptr;
    const PropertyEdit edit = std::move(edit_);
    const bool emitted = std::exchange(begunEmitted_, false);
    std::vector<PropertyValue> before = std::move(before_);
    std::vector<PropertyValue> after = std::move(after_);
    before_.clear();
    after_.clear();
    const bool ran = std::exchange(setRan_, false);
    const std::shared_ptr<const PropertyDesc> d = desc_;
    const std::shared_ptr<const PropertySet> set = grid->set_;
    // Only the grid's removal stops the hooks: a row dropped by a re-entrant setProperties still
    // restores every object and ends its edit once. No member is used from here on.
    const auto removed = [&] { return PropertyGrid::lost(grid, gridAlive); };
    if (how == End::Cancel && ran && d->set) {
        for (std::size_t o = 0; o < before.size(); ++o) {
            if (std::holds_alternative<std::monostate>(before[o])) continue;
            try {
                d->set(o, before[o]);
            } catch (...) {
                // Restore errors are swallowed: the edit still ends.
            }
            if (removed()) return;
        }
    }
    // A throwing endEdit still ends the edit: the undo entry, editEnded and the refresh follow,
    // then it propagates. The grid's own endEdit and push are not history moves.
    std::exception_ptr endError;
    {
        const PropertyGrid::HistoryQuiet quiet(*grid);
        if (set && set->endEdit) {
            try {
                set->endEdit(edit, committed);
            } catch (...) {
                endError = std::current_exception();
            }
        }
        // An edit in which a value was set is one undo entry (none when no set ran).
        if (committed && ran && *gridAlive) {
            try {
                grid->pushValueUndo(edit, d, std::move(before), std::move(after));
            } catch (...) {
                if (!endError) endError = std::current_exception();
            }
        }
    }
    if (!removed()) {
        if (emitted) grid->editEnded.emit(edit, committed);
        // A history move refreshes after its own writes.
        if (how != End::History && !removed()) grid->refreshAll();
    }
    if (endError) std::rethrow_exception(endError);
}

// ---- Undo ----

namespace detail {

PropertyUndoCommand::PropertyUndoCommand(PropertyGrid& grid, PropertyEdit edit, std::shared_ptr<const PropertyDesc> desc,
                                         std::vector<PropertyValue> before, std::vector<PropertyValue> after)
    : grid_(&grid), gridAlive_(grid.alive_), edit_(std::move(edit)), desc_(std::move(desc)),
      before_(std::move(before)), after_(std::move(after)) {
    // Only the objects whose value was read before and set during the edit are written.
    before_.resize(std::min(before_.size(), after_.size()));
    after_.resize(before_.size());
    for (std::size_t o = 0; o < before_.size(); ++o)
        if (std::holds_alternative<std::monostate>(before_[o]) || std::holds_alternative<std::monostate>(after_[o])) {
            before_[o] = PropertyValue{};
            after_[o] = PropertyValue{};
        }
}

PropertyUndoCommand::PropertyUndoCommand(PropertyGrid& grid, PropertyEdit edit, std::shared_ptr<const PropertyArray> array,
                                         PropertyGrid::Structural op, std::vector<std::any> before,
                                         std::vector<std::any> after)
    : grid_(&grid), gridAlive_(grid.alive_), edit_(std::move(edit)), array_(std::move(array)),
      snapsBefore_(std::move(before)), snapsAfter_(std::move(after)), op_(op), set_(grid.set_) {}

void PropertyUndoCommand::redo() {
    if (std::exchange(fresh_, false)) return;  // push(): the edit is already applied
    write(false);
}

void PropertyUndoCommand::undo() { write(true); }

void PropertyUndoCommand::write(bool undo) {
    const std::shared_ptr<bool> alive = gridAlive_;
    std::optional<Scope> scope;
    if (*alive) {
        scope.emplace(*grid_);
        grid_->endEditForHistory();  // the history wins over an open edit
    }
    // Every object is written; the first error propagates afterwards (the stack then keeps its
    // index).
    std::exception_ptr error;
    if (array_) {
        if (undo && snapsAfter_.empty() && array_->save) {
            // The state to redo to, saved now (an error propagates before anything changed).
            std::vector<std::any> after;
            after.reserve(snapsBefore_.size());
            for (std::size_t o = 0; o < snapsBefore_.size(); ++o) after.push_back(array_->save(o));
            snapsAfter_ = std::move(after);
        }
        const std::vector<std::any>& snaps = undo ? snapsBefore_ : snapsAfter_;
        if (array_->restore)
            for (std::size_t o = 0; o < snaps.size(); ++o) {
                try {
                    array_->restore(o, snaps[o]);
                } catch (...) {
                    if (!error) error = std::current_exception();
                }
            }
    } else if (desc_->set) {
        const std::vector<PropertyValue>& values = undo ? before_ : after_;
        for (std::size_t o = 0; o < values.size(); ++o) {
            if (std::holds_alternative<std::monostate>(values[o])) continue;
            try {
                desc_->set(o, values[o]);
            } catch (...) {
                if (!error) error = std::current_exception();
            }
        }
    }
    if (*alive) {
        const PropertyGrid::Structural op = undo ? PropertyGrid::inverse(op_) : op_;
        grid_->refreshForHistory(edit_.path, array_ ? &op : nullptr, set_.lock() == grid_->set_);
    }
    if (error) std::rethrow_exception(error);
}

}  // namespace detail

PropertyGrid& PropertyGrid::setUndoStack(UndoStack* stack) {
    if (stack == undoStack_ || inTeardownHook_) return *this;
    undoChanged_.disconnect();
    undoGone_.disconnect();
    undoStack_ = stack;
    if (!stack) return *this;
    undoRevision_ = stack->historyRevision();
    undoChanged_ = stack->changed.connect([this] { historyChanged(); });
    undoGone_ = stack->destroyed.connect([this] {
        undoChanged_.disconnect();
        undoGone_.disconnect();
        undoStack_ = nullptr;
    });
    return *this;
}

void PropertyGrid::pushUndo(std::unique_ptr<UndoCommand> c) {
    if (!undoStack_) return;
    const HistoryQuiet quiet(*this);
    undoStack_->push(std::move(c));
}

void PropertyGrid::pushValueUndo(const PropertyEdit& edit, std::shared_ptr<const PropertyDesc> desc,
                                 std::vector<PropertyValue> before, std::vector<PropertyValue> after) {
    if (!undoStack_) return;
    // Nothing to undo unless some object was both read before and set (a getter that threw at
    // begin leaves no snapshot): no entry that does nothing.
    bool any = false;
    for (std::size_t o = 0; o < std::min(before.size(), after.size()) && !any; ++o)
        any = !std::holds_alternative<std::monostate>(before[o]) && !std::holds_alternative<std::monostate>(after[o]);
    if (!any) return;
    pushUndo(std::make_unique<detail::PropertyUndoCommand>(*this, edit, std::move(desc), std::move(before),
                                                           std::move(after)));
}

void PropertyGrid::historyChanged() {
    // The stack moved through its history (undo, redo, clear), not a push, merge or limit drop.
    const std::uint64_t revision = undoStack_->historyRevision();
    const bool moved = revision != undoRevision_;
    undoRevision_ = revision;
    if (!moved || undoQuiet_ > 0 || inTeardownHook_ || !openEdit_) return;
    const std::shared_ptr<bool> alive = alive_;
    const Scope scope(*this);
    openEdit_->endForHistory();
    if (lost(this, alive)) return;
    try {
        refreshAll();
    } catch (...) {
        // Errors show in the rows.
    }
}

void PropertyGrid::endEditForHistory() {
    if (openEdit_ && !inTeardownHook_) openEdit_->endForHistory();
}

void PropertyGrid::refreshForHistory(const Path& path, const Structural* op, bool remap) noexcept {
    if (inTeardownHook_ || lost(this, alive_)) return;
    // The stored expansion follows the elements whether or not the array is shown, but only while
    // the grid shows the objects the entry changed.
    if (op && remap) remapStructural(path, *op);
    auto row = rows_.find(path);
    if (row == rows_.end()) return;
    // The history wrote the property: a refusal shown for it ends, and the values show.
    if (row->second->ctx_.refusal_) row->second->ctx_.setRefusal(std::nullopt);
    try {
        if (op) {
            invalidateBranch(path);
            reconcile(false, true);  // every shown row is refreshed
        } else {
            refreshAll();
        }
    } catch (...) {
        // Errors show in the rows.
    }
}

}  // namespace wb
