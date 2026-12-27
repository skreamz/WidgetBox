#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// One undoable edit. redo() applies it (push() calls it once), undo() reverts it.
///
/// Merging: when a pushed command has the same mergeId() (not -1) as the entry on top of the
/// stack, the stack calls top.mergeWith(pushed) and, when that returns true, drops the pushed
/// command (its redo() has already run). mergeWith must fold `next` into *this so one undo()
/// reverts both, and one redo() reapplies both.
class UndoCommand {
public:
    virtual ~UndoCommand() = default;
    virtual void redo() = 0;
    virtual void undo() = 0;
    virtual std::string label() const { return {}; }
    virtual int mergeId() const { return -1; }
    virtual bool mergeWith(const UndoCommand& /*next*/) { return false; }
};

class UndoStack;
class UndoBinding;
UndoBinding bindUndoCommands(UndoStack&, Command&, Command&);

/// A linear undo history.
///
/// - push() runs redo() first. When that throws nothing is pushed and the stack is unchanged.
///   The redo tail (entries that were undone) is discarded by a successful push.
/// - undo()/redo() with nothing to undo/redo do nothing. When the command throws, the index is
///   unchanged and the exception propagates.
/// - Merging (see UndoCommand) never crosses the clean point: a command is not merged into the
///   entry that is the clean state, and commands inside a macro are never merged.
/// - The limit (default 0 = unlimited) bounds count(). The oldest applied entries are dropped
///   first (when everything is undone, the end of the redo tail goes instead). A dropped clean
///   state makes the stack unclean for good until setClean().
/// - Macros: beginMacro/endMacro group the commands pushed in between into one entry, undone in
///   reverse. Macros nest and make one entry; an empty one adds nothing. While a macro is open
///   undo(), redo(), clear() and setClean() throw std::logic_error, and isClean() is false once
///   the macro has done anything. When a macro entry's child throws during undo (redo), the
///   children already reverted (applied) are put back (reverted), best effort and in the
///   reverse order, so the state is as before the call when that succeeds. A child that throws
///   during this rollback has its error swallowed and the rollback goes on with the next child;
///   that child (and the state it manages) is then left as its own failed operation left it.
///   The original exception is rethrown and the index is unchanged either way. MacroGuard /
///   macro(label) is the exception-safe way to open a macro.
/// - A throwing mergeWith is ignored: the command becomes its own entry (every applied edit
///   stays undoable). Destroying the stack leaves bound Undo/Redo commands disabled with their
///   bind-time labels.
/// - Re-entrancy: every mutating member throws std::logic_error when called from inside a
///   command's redo()/undo() (a handler that pushes, undoes or clears). `changed` and
///   `cleanChanged` are emitted after the operation completed, with the stack consistent, so
///   their handlers may use the stack. Destroying the stack from inside a redo()/undo() calls
///   std::terminate (the running command would die with it).
///
/// The lambda push() merges equal mergeIds by keeping the first undo and the latest redo. That
/// is correct only for lambdas that SET state (redo sets the new absolute value, undo restores
/// the old absolute value); a lambda that applies a delta must not use a mergeId.
class UndoStack {
public:
    UndoStack();
    UndoStack(const UndoStack&) = delete;
    UndoStack& operator=(const UndoStack&) = delete;
    ~UndoStack();

    void push(std::unique_ptr<UndoCommand> c);
    void push(std::string label, std::function<void()> redo, std::function<void()> undo,
              int mergeId = -1);

    bool canUndo() const;
    bool canRedo() const;
    void undo();
    void redo();
    /// The label of the entry undo()/redo() would act on; empty when there is none.
    std::string undoLabel() const;
    std::string redoLabel() const;

    /// Number of applied entries (the position in the history).
    std::size_t index() const { return index_; }
    std::size_t count() const { return entries_.size(); }
    /// Counts the moves through the history: each undo() and redo() that acted, and each clear().
    /// Pushes, merges, macros, setClean() and limit drops leave it unchanged, so a change of it
    /// tells a redo apart from a push that discards a one-entry redo tail (both raise index()
    /// without changing count()).
    std::uint64_t historyRevision() const { return revision_; }
    /// The most entries kept; 0 (the default) keeps every one.
    ///@{
    void setLimit(std::size_t n);
    std::size_t limit() const { return limit_; }
    ///@}
    void clear();

    /// setClean marks the current position as the clean (saved) state; isClean() is whether the
    /// stack is there.
    ///@{
    void setClean();
    bool isClean() const;
    ///@}

    void beginMacro(std::string label);
    void endMacro();
    bool inMacro() const { return !macros_.empty(); }

    /// Ends the macro it opened when destroyed, also while an exception unwinds. The destructor
    /// does nothing when the stack is gone, when that macro was already ended by hand (it never
    /// closes an outer macro, nor a different macro begun at the same depth), when it is not the
    /// innermost open macro, or when it runs inside a command's redo()/undo() (endMacro would
    /// throw there; the error is swallowed and the macro stays open). An error from endMacro()
    /// or a `changed` handler in the destructor is swallowed.
    class [[nodiscard]] MacroGuard {
    public:
        MacroGuard(MacroGuard&& o) noexcept
            : s_(std::exchange(o.s_, nullptr)), alive_(std::move(o.alive_)), depth_(o.depth_),
              id_(o.id_) {}
        MacroGuard(const MacroGuard&) = delete;
        MacroGuard& operator=(const MacroGuard&) = delete;
        MacroGuard& operator=(MacroGuard&&) = delete;
        ~MacroGuard();

    private:
        friend class UndoStack;
        MacroGuard(UndoStack& s, std::size_t depth, std::uint64_t id);
        UndoStack* s_;
        std::weak_ptr<bool> alive_;
        std::size_t depth_;
        std::uint64_t id_;
    };
    /// beginMacro(label) and a guard that calls endMacro().
    [[nodiscard]] MacroGuard macro(std::string label);

    /// After every push, merge, undo, redo, clear, limit drop, beginMacro and endMacro.
    Signal<> changed;
    Signal<bool> cleanChanged;
    /// Emitted first thing in the destructor (before the bound commands are released), with the
    /// stack still intact. Its handlers must not throw (the destructor would call std::terminate),
    /// nor use the stack's mutating members.
    Signal<> destroyed;

private:
    class Macro;
    struct Guard;
    friend UndoBinding bindUndoCommands(UndoStack&, Command&, Command&);

    void append(std::unique_ptr<UndoCommand> c);
    void enforceLimit();
    bool macroDirty() const;
    void finish(bool wasClean, bool didChange);

    std::vector<std::unique_ptr<UndoCommand>> entries_;
    std::vector<std::unique_ptr<Macro>> macros_;
    std::size_t index_ = 0;
    std::size_t limit_ = 0;
    std::optional<std::size_t> clean_{0};  ///< nullopt: unreachable
    int busy_ = 0;
    std::uint64_t nextMacroId_ = 1;
    std::uint64_t revision_ = 0;  ///< historyRevision()
    /// Emitted in the destructor right after the public `destroyed` (bindings reset their
    /// commands); separate so host handlers see the commands still bound.
    Signal<> destroyed_;
    std::shared_ptr<bool> alive_;  ///< weak link for bindings
};

/// Keeps two commands in step with a stack. Move-only RAII: destroying it disconnects
/// everything. A command removed from its registry is dropped (the binding then ignores it) with
/// its bind-time label back (its enabled state stays); a binding that outlives its stack, or
/// whose commands are gone, does nothing.
///
/// The most recent binding of a command owns it. Binding the same commands again (to switch
/// documents, say) makes the earlier binding inert: it stops reacting to its stack and to the
/// commands, and destroying it changes nothing. Destroying the active binding disables both
/// commands and restores their bind-time labels (each command, and each of the two properties,
/// even when a `changed` handler throws; such errors are swallowed); an older binding still alive
/// stays inert.
class UndoBinding {
public:
    UndoBinding() = default;
    UndoBinding(const UndoBinding&) = delete;
    UndoBinding& operator=(const UndoBinding&) = delete;
    UndoBinding(UndoBinding&&) noexcept = default;
    UndoBinding& operator=(UndoBinding&&) noexcept = default;
    ~UndoBinding() = default;

    /// The words before an entry's name ("&Undo" in "&Undo Typing"), for an app that changes its
    /// language: both commands show them at once, and through later changes of the stack; they
    /// take the place of the bind-time labels, so the commands have them when the binding ends,
    /// and a later binding carries them on. A command that is gone, or that a newer binding owns,
    /// is left alone; an empty binding does nothing. When a `changed` handler throws, both labels
    /// are set all the same and the first error is rethrown.
    void setLabels(std::string undo, std::string redo);

private:
    friend UndoBinding bindUndoCommands(UndoStack&, Command&, Command&);
    struct State;
    std::shared_ptr<State> state_;
    std::vector<ScopedConnection> conns_;
};

/// Undo/Redo are enabled only while canUndo()/canRedo() and not inMacro(). Their labels are
/// prefix + " " + undoLabel() (just the prefix when that is empty) with '&' escaped as "&&",
/// the prefix being the command's label when first bound ("Undo"/"Redo" by convention), or what
/// UndoBinding::setLabels gave. A rebinding carries that prefix forward from the binding it
/// replaces, so prefixes never stack. Triggering a command calls the stack's undo()/redo(). The stack must outlive the
/// binding or be destroyed first (then the binding does nothing).
[[nodiscard]] UndoBinding bindUndoCommands(UndoStack& s, Command& undo, Command& redo);

/// @}

}  // namespace wb
