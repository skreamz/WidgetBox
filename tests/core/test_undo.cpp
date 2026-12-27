#include <doctest/doctest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/undo.hpp"

namespace {

// Pushes "value += n" (a delta, so never merged).
void pushAdd(wb::UndoStack& s, int& value, int n, const char* label = "Add") {
    s.push(label, [&value, n] { value += n; }, [&value, n] { value -= n; });
}

// Pushes an absolute set, merging on id.
void pushSet(wb::UndoStack& s, int& value, int to, int id = 7) {
    const int old = value;
    s.push("Set", [&value, to] { value = to; }, [&value, old] { value = old; }, id);
}

struct Logged : wb::UndoCommand {
    Logged(std::vector<std::string>& log, std::string n, bool throwUndo = false)
        : log_(log), n_(std::move(n)), throwUndo_(throwUndo) {}
    void redo() override { log_.push_back("redo " + n_); }
    void undo() override {
        if (throwUndo_) throw std::runtime_error("undo " + n_);
        log_.push_back("undo " + n_);
    }
    std::vector<std::string>& log_;
    std::string n_;
    bool throwUndo_;
};

}  // namespace

TEST_CASE("push does and undo undoes") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 5);
    CHECK(value == 5);
    s.undo();
    CHECK(value == 0);
    s.redo();
    CHECK(value == 5);
}

TEST_CASE("push discards the redo tail") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    s.undo();
    pushAdd(s, value, 3);
    CHECK(s.count() == 2);
    CHECK_FALSE(s.canRedo());
    CHECK(value == 4);
}

TEST_CASE("consecutive mergeable commands merge into one entry") {
    wb::UndoStack s;
    int value = 0;
    pushSet(s, value, 1);
    pushSet(s, value, 2);
    pushSet(s, value, 3);
    CHECK(s.count() == 1);
    CHECK(value == 3);
    s.undo();
    CHECK(value == 0);
    s.redo();
    CHECK(value == 3);
}

TEST_CASE("no merge across the clean point") {
    wb::UndoStack s;
    int value = 0;
    pushSet(s, value, 1);
    s.setClean();
    pushSet(s, value, 2);
    CHECK(s.count() == 2);
    CHECK_FALSE(s.isClean());
    s.undo();
    CHECK(s.isClean());
}

TEST_CASE("limit drops the oldest and makes an unreachable clean state") {
    wb::UndoStack s;
    int value = 0;
    s.setClean();
    s.setLimit(2);
    CHECK(s.limit() == 2);
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    pushAdd(s, value, 3);
    CHECK(s.count() == 2);
    CHECK(s.index() == 2);
    while (s.canUndo()) {
        CHECK_FALSE(s.isClean());
        s.undo();
    }
    CHECK_FALSE(s.isClean());
    CHECK(value == 1);  // the dropped entry is not undoable
}

TEST_CASE("limit eviction shifts a reachable clean index") {
    wb::UndoStack s;
    int value = 0;
    s.setLimit(3);
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    s.setClean();  // index 2
    pushAdd(s, value, 3);
    pushAdd(s, value, 4);  // drops the first: clean index becomes 1
    CHECK(s.count() == 3);
    s.undo();
    s.undo();
    CHECK(s.isClean());
}

TEST_CASE("setLimit evicts at once, and from the redo tail when everything is undone") {
    wb::UndoStack s;
    int value = 0;
    int fired = 0;
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    pushAdd(s, value, 3);
    s.undo();
    s.undo();
    s.undo();
    s.changed.connect([&] { ++fired; });
    s.setLimit(1);
    CHECK(s.count() == 1);
    CHECK(s.index() == 0);
    CHECK(fired == 1);
    s.redo();
    CHECK(value == 1);
}

TEST_CASE("a macro is one entry and undoes in reverse") {
    wb::UndoStack s;
    std::vector<std::string> log;
    s.beginMacro("Both");
    CHECK(s.inMacro());
    s.push(std::make_unique<Logged>(log, "a"));
    s.push(std::make_unique<Logged>(log, "b"));
    s.endMacro();
    CHECK_FALSE(s.inMacro());
    CHECK(s.count() == 1);
    CHECK(s.undoLabel() == "Both");
    log.clear();
    s.undo();
    CHECK(log == std::vector<std::string>{"undo b", "undo a"});
    log.clear();
    s.redo();
    CHECK(log == std::vector<std::string>{"redo a", "redo b"});
}

TEST_CASE("nested macros make one entry") {
    wb::UndoStack s;
    int value = 0;
    s.beginMacro("outer");
    pushAdd(s, value, 1);
    s.beginMacro("inner");
    pushAdd(s, value, 2);
    s.endMacro();
    pushAdd(s, value, 4);
    s.endMacro();
    CHECK(s.count() == 1);
    CHECK(value == 7);
    s.undo();
    CHECK(value == 0);
    s.redo();
    CHECK(value == 7);
}

TEST_CASE("an empty macro adds nothing") {
    wb::UndoStack s;
    s.beginMacro("nothing");
    s.beginMacro("also nothing");
    s.endMacro();
    s.endMacro();
    CHECK(s.count() == 0);
    CHECK(s.isClean());
}

TEST_CASE("a macro makes the stack unclean while it has done something") {
    wb::UndoStack s;
    int value = 0;
    std::vector<bool> events;
    s.cleanChanged.connect([&](bool c) { events.push_back(c); });
    s.beginMacro("m");
    CHECK(events.empty());
    pushAdd(s, value, 1);
    CHECK_FALSE(s.isClean());
    s.endMacro();
    CHECK(events == std::vector<bool>{false});
}

TEST_CASE("push from inside undo throws logic_error") {
    struct Pusher : wb::UndoCommand {
        explicit Pusher(wb::UndoStack& s) : s_(s) {}
        void redo() override {}
        void undo() override { s_.push("inner", [] {}, [] {}); }
        wb::UndoStack& s_;
    };
    wb::UndoStack s;
    s.push(std::make_unique<Pusher>(s));
    CHECK_THROWS_AS(s.undo(), std::logic_error);
    CHECK(s.index() == 1);  // the undo threw: unchanged
    CHECK(s.count() == 1);
}

TEST_CASE("clear and undo from inside redo throw logic_error and the stack stays usable") {
    wb::UndoStack s;
    int value = 0;
    struct Evil : wb::UndoCommand {
        explicit Evil(wb::UndoStack& s) : s_(s) {}
        void redo() override { s_.clear(); }
        void undo() override {}
        wb::UndoStack& s_;
    };
    CHECK_THROWS_AS(s.push(std::make_unique<Evil>(s)), std::logic_error);
    CHECK(s.count() == 0);
    pushAdd(s, value, 1);  // the guard was released
    CHECK(s.count() == 1);
}

TEST_CASE("changed handlers may use the stack") {
    wb::UndoStack s;
    int value = 0;
    bool done = false;
    s.changed.connect([&] {
        if (!done && s.count() == 1) {
            done = true;
            s.undo();
        }
    });
    pushAdd(s, value, 3);
    CHECK(value == 0);
    CHECK(s.index() == 0);
}

TEST_CASE("undo inside an open macro throws logic_error") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1);
    s.beginMacro("m");
    CHECK_THROWS_AS(s.undo(), std::logic_error);
    CHECK_THROWS_AS(s.redo(), std::logic_error);
    CHECK_THROWS_AS(s.clear(), std::logic_error);
    CHECK_THROWS_AS(s.setClean(), std::logic_error);
    s.endMacro();
}

TEST_CASE("endMacro without beginMacro throws logic_error") {
    wb::UndoStack s;
    CHECK_THROWS_AS(s.endMacro(), std::logic_error);
}

TEST_CASE("a throwing redo during push pushes nothing") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1);
    s.undo();
    int fired = 0;
    s.changed.connect([&] { ++fired; });
    CHECK_THROWS_AS(s.push("bad", [] { throw std::runtime_error("x"); }, [] {}),
                    std::runtime_error);
    CHECK(s.count() == 1);  // the redo tail is kept
    CHECK(s.canRedo());
    CHECK(fired == 0);
    pushAdd(s, value, 2);  // usable afterwards
    CHECK(s.count() == 1);
}

TEST_CASE("a throwing undo leaves the index unchanged") {
    wb::UndoStack s;
    std::vector<std::string> log;
    s.push(std::make_unique<Logged>(log, "a", true));
    CHECK_THROWS_AS(s.undo(), std::runtime_error);
    CHECK(s.index() == 1);
    CHECK(s.canUndo());
}

TEST_CASE("a throwing child undo re-applies the macro's reverted children") {
    wb::UndoStack s;
    std::vector<std::string> log;
    s.beginMacro("m");
    s.push(std::make_unique<Logged>(log, "a", true));  // reverted last: throws
    s.push(std::make_unique<Logged>(log, "b"));
    s.push(std::make_unique<Logged>(log, "c"));
    s.endMacro();
    log.clear();
    CHECK_THROWS_AS(s.undo(), std::runtime_error);
    CHECK(log == std::vector<std::string>{"undo c", "undo b", "redo b", "redo c"});
    CHECK(s.index() == 1);
}

TEST_CASE("a throwing child redo undoes the applied children") {
    struct BadRedo : wb::UndoCommand {
        int n = 0;
        void redo() override { if (n++ > 0) throw std::runtime_error("r"); }
        void undo() override {}
    };
    wb::UndoStack s;
    std::vector<std::string> log;
    s.beginMacro("m");
    s.push(std::make_unique<Logged>(log, "a"));
    s.push(std::make_unique<BadRedo>());
    s.endMacro();
    s.undo();
    log.clear();
    CHECK_THROWS_AS(s.redo(), std::runtime_error);
    CHECK(log == std::vector<std::string>{"redo a", "undo a"});
    CHECK(s.index() == 0);
}

TEST_CASE("changed and cleanChanged fire") {
    wb::UndoStack s;
    int value = 0;
    int changes = 0;
    std::vector<bool> cleans;
    s.changed.connect([&] { ++changes; });
    s.cleanChanged.connect([&](bool c) { cleans.push_back(c); });
    s.setClean();
    CHECK(changes == 0);
    pushAdd(s, value, 1);
    CHECK(changes == 1);
    CHECK(cleans == std::vector<bool>{false});
    s.undo();
    CHECK(changes == 2);
    CHECK(cleans == (std::vector<bool>{false, true}));
    s.redo();
    CHECK(changes == 3);
    s.clear();
    CHECK(changes == 4);
    CHECK(cleans == (std::vector<bool>{false, true, false, true}));
    s.beginMacro("m");
    CHECK(changes == 5);
    s.endMacro();
    CHECK(changes == 6);
}

TEST_CASE("bound commands follow canUndo, canRedo and labels") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, undo, redo);
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    pushAdd(s, value, 1, "Move");
    CHECK(undo.enabled());
    CHECK(undo.label() == "Undo Move");
    CHECK_FALSE(redo.enabled());
    CHECK(redo.label() == "Redo");
    CHECK(undo.trigger());
    CHECK(value == 0);
    CHECK(redo.enabled());
    CHECK(redo.label() == "Redo Move");
    CHECK(redo.trigger());
    CHECK(value == 1);
}

TEST_CASE("the prefix is the label the command had at bind time") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "&Annulla");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, undo, redo);
    pushAdd(s, value, 1, "Move");
    CHECK(undo.label() == "&Annulla Move");
}

TEST_CASE("Undo is disabled while a macro is open") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, undo, redo);
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    s.undo();
    CHECK(undo.enabled());
    CHECK(redo.enabled());
    s.beginMacro("m");
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    s.endMacro();
    CHECK(undo.enabled());
    CHECK(redo.enabled());
}

TEST_CASE("a binding whose command is removed does nothing") {
    wb::Context ctx;
    auto& undoRef = ctx.commands().add("undo", "Undo");
    auto& redoRef = ctx.commands().add("redo", "Redo");
    // Extra owners keep the commands alive across remove(), so only the `removed` handler
    // (not an expired weak_ptr) can stop the binding from touching them.
    auto undo = undoRef.shared_from_this();
    auto redo = redoRef.shared_from_this();
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, *undo, *redo);
    pushAdd(s, value, 1);
    REQUIRE(undo->enabled());
    CHECK(ctx.commands().remove("undo"));
    CHECK(ctx.commands().remove("redo"));
    s.undo();  // would disable Undo and enable Redo if the binding still drove them
    CHECK(undo->enabled());
    CHECK_FALSE(redo->enabled());
    CHECK(undo->label() == "Undo");  // the removal gave back the bind-time label
    CHECK(redo->label() == "Redo");
}

TEST_CASE("an ampersand in an undo label is escaped") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, undo, redo);
    pushAdd(s, value, 1, "Fish & Chips");
    CHECK(undo.label() == "Undo Fish && Chips");
    CHECK(undo.plainLabel() == "Undo Fish & Chips");
}

TEST_CASE("a binding that outlives its stack does nothing") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    int value = 0;
    wb::UndoBinding b;
    {
        auto s = std::make_unique<wb::UndoStack>();
        b = wb::bindUndoCommands(*s, undo, redo);
        pushAdd(*s, value, 1);
        CHECK(undo.enabled());
    }
    undo.setEnabled(true);
    CHECK(undo.trigger());
    redo.setEnabled(true);
    CHECK(redo.trigger());
    CHECK(value == 1);
}

TEST_CASE("a binding destroyed before its stack stops updating the commands") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    {
        auto b = wb::bindUndoCommands(s, undo, redo);
    }
    pushAdd(s, value, 1);
    CHECK_FALSE(undo.enabled());
    undo.setEnabled(true);
    CHECK(undo.trigger());
    CHECK(value == 1);
}

TEST_CASE("a changed handler may destroy the stack (push)") {
    auto s = std::make_unique<wb::UndoStack>();
    int value = 0;
    int cleans = 0;
    s->cleanChanged.connect([&](bool) { ++cleans; });
    s->changed.connect([&] { s.reset(); });
    pushAdd(*s, value, 1);
    CHECK(s == nullptr);
    CHECK(value == 1);
    CHECK(cleans == 0);
}

TEST_CASE("a changed handler may destroy the stack (bound Undo trigger)") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    auto s = std::make_unique<wb::UndoStack>();
    int value = 0;
    auto b = wb::bindUndoCommands(*s, undo, redo);
    pushAdd(*s, value, 1);
    s->changed.connect([&] { s.reset(); });
    CHECK(undo.trigger());
    CHECK(s == nullptr);
    CHECK(value == 0);
}

TEST_CASE("a throwing mergeWith pushes the command as its own entry") {
    struct Merger : wb::UndoCommand {
        Merger(int& v, int to) : v_(v), to_(to), old_(v) {}
        void redo() override { v_ = to_; }
        void undo() override { v_ = old_; }
        int mergeId() const override { return 3; }
        bool mergeWith(const wb::UndoCommand&) override { throw std::runtime_error("m"); }
        int& v_;
        int to_, old_;
    };
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, undo, redo);
    s.push(std::make_unique<Merger>(value, 1));
    s.push(std::make_unique<Merger>(value, 2));
    s.undo();
    s.undo();  // now both can be redone
    CHECK(redo.enabled());
    s.redo();
    int fired = 0;
    s.changed.connect([&] { ++fired; });
    s.push(std::make_unique<Merger>(value, 5));  // discards the tail, merge throws
    CHECK(fired == 1);
    CHECK(s.count() == 2);
    CHECK(value == 5);
    CHECK_FALSE(redo.enabled());
    s.undo();
    CHECK(value == 1);
    s.undo();
    CHECK(value == 0);
}

TEST_CASE("a clean state in a discarded redo tail is unreachable") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    s.setClean();  // index 2
    s.undo();
    pushAdd(s, value, 3);  // discards the tail that held the clean state
    s.undo();
    CHECK_FALSE(s.isClean());
    pushAdd(s, value, 4);
    CHECK_FALSE(s.isClean());
    s.undo();
    CHECK_FALSE(s.isClean());
}

TEST_CASE("setLimit dropping the redo tail drops a clean state in it") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    pushAdd(s, value, 3);
    s.setClean();  // index 3
    s.undo();
    s.undo();
    s.undo();  // index 0, everything is redo tail
    s.setLimit(2);  // drops the tail's end, which held the clean state
    CHECK(s.count() == 2);
    s.redo();
    s.redo();
    CHECK_FALSE(s.isClean());
    pushAdd(s, value, 4);  // the stack is full again: still no clean state
    CHECK_FALSE(s.isClean());
    s.undo();
    CHECK_FALSE(s.isClean());
}

TEST_CASE("bound commands are disabled and relabelled when the stack dies") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    int value = 0;
    auto b = wb::UndoBinding{};
    {
        auto s = std::make_unique<wb::UndoStack>();
        b = wb::bindUndoCommands(*s, undo, redo);
        pushAdd(*s, value, 1, "Move");
        pushAdd(*s, value, 2, "Other");
        s->undo();
        REQUIRE(undo.enabled());
        REQUIRE(redo.enabled());
        REQUIRE(redo.label() == "Redo Other");
    }
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    CHECK(undo.label() == "Undo");
    CHECK(redo.label() == "Redo");
}

TEST_CASE("a MacroGuard ends the macro, also when an exception unwinds") {
    wb::UndoStack s;
    int value = 0;
    {
        auto g = s.macro("scoped");
        CHECK(s.inMacro());
        pushAdd(s, value, 1);
    }
    CHECK_FALSE(s.inMacro());
    CHECK(s.count() == 1);
    CHECK(s.undoLabel() == "scoped");
    try {
        auto g = s.macro("thrown");
        pushAdd(s, value, 2);
        throw std::runtime_error("boom");
    } catch (const std::runtime_error&) {
    }
    CHECK_FALSE(s.inMacro());
    CHECK(s.count() == 2);
    s.undo();  // usable again
    CHECK(value == 1);
}

TEST_CASE("setClean and setLimit from inside an undo handler throw logic_error") {
    struct Evil : wb::UndoCommand {
        explicit Evil(wb::UndoStack& s) : s_(s) {}
        void redo() override {}
        void undo() override {
            try { s_.setClean(); } catch (const std::logic_error&) { ++caught; }
            try { s_.setLimit(1); } catch (const std::logic_error&) { ++caught; }
        }
        wb::UndoStack& s_;
        int caught = 0;
    };
    wb::UndoStack s;
    auto e = std::make_unique<Evil>(s);
    auto* raw = e.get();
    s.push(std::move(e));
    s.undo();
    CHECK(raw->caught == 2);
    CHECK(s.limit() == 0);
}

TEST_CASE("an empty macro keeps the redo tail") {
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1);
    s.undo();
    s.beginMacro("nothing");
    s.endMacro();
    CHECK(s.canRedo());
    CHECK(s.count() == 1);
}

TEST_CASE("a MacroGuard that outlives its stack does nothing") {
    auto s = std::make_unique<wb::UndoStack>();
    int value = 0;
    {
        auto g = s->macro("m");
        pushAdd(*s, value, 1);
        s.reset();
    }  // the guard is destroyed after the stack
    CHECK(value == 1);
}

TEST_CASE("a manual endMacro inside a guard's scope leaves the destructor idle") {
    wb::UndoStack s;
    int value = 0;
    s.beginMacro("outer");
    {
        auto g = s.macro("inner");
        pushAdd(s, value, 1);
        s.endMacro();  // closes inner by hand
        CHECK(s.inMacro());
    }
    CHECK(s.inMacro());  // the guard did not close the outer macro
    pushAdd(s, value, 2);
    s.endMacro();
    CHECK_FALSE(s.inMacro());
    CHECK(s.count() == 1);
    {
        auto g = s.macro("again");
        s.endMacro();
        s.beginMacro("other");  // a different macro at the same depth
        {
            auto g2 = s.macro("nested");
        }
    }
    CHECK(s.inMacro());  // g saw that "again" is gone and left "other" open
    s.endMacro();
}

TEST_CASE("a MacroGuard destroyed inside an undo handler cannot close the macro") {
    struct Evil : wb::UndoCommand {
        explicit Evil(wb::UndoStack& s) : s_(s) {}
        void redo() override {}
        void undo() override {
            // beginMacro throws here, so there is nothing to guard
            try { auto g = s_.macro("x"); } catch (const std::logic_error&) { ++caught; }
        }
        wb::UndoStack& s_;
        int caught = 0;
    };
    wb::UndoStack s;
    auto e = std::make_unique<Evil>(s);
    auto* raw = e.get();
    s.push(std::move(e));
    s.undo();
    CHECK(raw->caught == 1);
    CHECK_FALSE(s.inMacro());
}

TEST_CASE("a moved-from MacroGuard is inert") {
    wb::UndoStack s;
    int value = 0;
    {
        auto g2 = [&] {
            auto g1 = s.macro("m");
            pushAdd(s, value, 1);
            auto moved = std::move(g1);
            return moved;
        }();
        CHECK(s.inMacro());  // g1's destruction closed nothing
    }
    CHECK_FALSE(s.inMacro());
    CHECK(s.count() == 1);
}

TEST_CASE("a throwing endMacro during unwinding is swallowed") {
    wb::UndoStack s;
    int value = 0;
    s.changed.connect([&] { if (!s.inMacro()) throw std::runtime_error("handler"); });
    try {
        auto g = s.macro("m");
        pushAdd(s, value, 1);
        throw std::logic_error("original");
    } catch (const std::logic_error&) {
    }
    CHECK_FALSE(s.inMacro());
    CHECK(s.count() == 1);
}

TEST_CASE("rebinding Undo and Redo to a second stack keeps the bind-time prefix") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack a, b;
    int value = 0;
    pushAdd(a, value, 1, "Typing");
    pushAdd(b, value, 2, "Delete");
    auto bind = wb::bindUndoCommands(a, undo, redo);
    REQUIRE(undo.label() == "Undo Typing");
    bind = wb::bindUndoCommands(b, undo, redo);  // switch documents
    CHECK(undo.label() == "Undo Delete");
    CHECK(redo.label() == "Redo");
    b.undo();
    CHECK(undo.label() == "Undo");
    CHECK(redo.label() == "Redo Delete");
    // A third binding still carries the first one's prefix forward.
    auto third = wb::bindUndoCommands(a, undo, redo);
    CHECK(undo.label() == "Undo Typing");
    CHECK(redo.label() == "Redo");
}

TEST_CASE("a binding's labels can be set in another language") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "&Undo");
    auto& redo = ctx.commands().add("redo", "&Redo");
    int value = 0;
    auto s = std::make_unique<wb::UndoStack>();
    pushAdd(*s, value, 1, "Move");
    auto b = wb::bindUndoCommands(*s, undo, redo);
    int changes = 0;
    wb::ScopedConnection counted = undo.changed.connect([&] { ++changes; });

    b.setLabels("&Annuler", "&R\u00e9tablir");
    CHECK(changes == 1);  // at once
    CHECK(undo.label() == "&Annuler Move");
    CHECK(undo.enabled());
    CHECK(redo.label() == "&R\u00e9tablir");
    CHECK_FALSE(redo.enabled());
    b.setLabels("&Annuler", "&R\u00e9tablir");
    CHECK(changes == 1);

    SUBCASE("later changes of the stack keep them") {
        s->undo();
        CHECK(undo.label() == "&Annuler");
        CHECK(redo.label() == "&R\u00e9tablir Move");
        s->redo();
        CHECK(undo.label() == "&Annuler Move");
    }
    SUBCASE("the commands have them when the binding ends") {
        b = {};
        CHECK(undo.label() == "&Annuler");
        CHECK(redo.label() == "&R\u00e9tablir");
        CHECK_FALSE(undo.enabled());
        // An empty or moved-from binding does nothing.
        b.setLabels("x", "y");
        CHECK(undo.label() == "&Annuler");
        CHECK(redo.label() == "&R\u00e9tablir");
    }
    SUBCASE("a newer binding carries them on, and the older one can't change them") {
        wb::UndoStack other;
        pushAdd(other, value, 1, "Turn");
        auto newer = wb::bindUndoCommands(other, undo, redo);
        CHECK(undo.label() == "&Annuler Turn");
        b.setLabels("x", "y");
        CHECK(undo.label() == "&Annuler Turn");
        CHECK(redo.label() == "&R\u00e9tablir");
        newer.setLabels("&Undo", "&Redo");
        CHECK(undo.label() == "&Undo Turn");
        CHECK(redo.label() == "&Redo");
    }
    SUBCASE("after the stack is gone they are the labels alone") {
        s.reset();
        CHECK(undo.label() == "&Annuler");
        b.setLabels("&Undo", "&Redo");
        CHECK(undo.label() == "&Undo");
        CHECK(redo.label() == "&Redo");
        CHECK_FALSE(undo.enabled());
    }
    SUBCASE("a command that is gone leaves the other") {
        ctx.commands().remove("undo");
        b.setLabels("&Undo", "&Redo");
        CHECK(redo.label() == "&Redo");
    }
    SUBCASE("a handler that throws at the first does not keep the second") {
        wb::ScopedConnection thrower = undo.changed.connect([] { throw std::runtime_error("no"); });
        CHECK_THROWS_AS(b.setLabels("&Undo", "&Redo"), std::runtime_error);
        CHECK(undo.label() == "&Undo Move");
        CHECK(redo.label() == "&Redo");
    }
    SUBCASE("a handler may end the binding") {
        wb::ScopedConnection ender = undo.changed.connect([&] { b = {}; });
        b.setLabels("&Undo", "&Redo");
        CHECK(undo.label() == "&Undo");
        CHECK(redo.label() == "&Redo");
        CHECK_FALSE(undo.enabled());
    }
}

TEST_CASE("destroying the active binding restores the labels and disables both commands") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "&Undo");
    auto& redo = ctx.commands().add("redo", "&Redo");
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1, "Move");
    pushAdd(s, value, 2, "Other");
    s.undo();
    {
        auto b = wb::bindUndoCommands(s, undo, redo);
        REQUIRE(undo.enabled());
        REQUIRE(redo.enabled());
        REQUIRE(undo.label() == "&Undo Move");
    }
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    CHECK(undo.label() == "&Undo");
    CHECK(redo.label() == "&Redo");
    // A new binding reads the restored labels.
    auto b2 = wb::bindUndoCommands(s, undo, redo);
    CHECK(undo.label() == "&Undo Move");
    CHECK(redo.label() == "&Redo Other");
}

TEST_CASE("with two bindings alive, Ctrl+Z undoes only the newest stack") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    auto& win = ctx.createWindow({.size{200, 200}});
    auto& undo = ctx.commands().add("undo", "Undo", wb::Shortcut::parse("Primary+Z"));
    auto& redo = ctx.commands().add("redo", "Redo", wb::Shortcut::parse("Primary+Shift+Z"));
    wb::UndoStack a, b;
    int va = 0, vb = 0;
    pushAdd(a, va, 1);
    pushAdd(b, vb, 1);
    auto older = wb::bindUndoCommands(a, undo, redo);
    auto newer = wb::bindUndoCommands(b, undo, redo);
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::Z, true, false, {.ctrl = true}});
    ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::Z, false, false, {.ctrl = true}});
    ctx.update(0);
    CHECK(va == 1);
    CHECK(vb == 0);
    CHECK(a.canUndo());
    CHECK_FALSE(b.canUndo());
    // The inert binding no longer follows its stack either.
    a.undo();
    CHECK_FALSE(undo.enabled());
    CHECK(redo.label() == "Redo Add");
    CHECK(undo.label() == "Undo");
}

TEST_CASE("destroying an inert binding changes nothing") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack a, b;
    int value = 0;
    pushAdd(a, value, 1, "Typing");
    pushAdd(b, value, 2, "Delete");
    auto older = std::make_unique<wb::UndoBinding>(wb::bindUndoCommands(a, undo, redo));
    auto newer = wb::bindUndoCommands(b, undo, redo);
    REQUIRE(undo.label() == "Undo Delete");
    older.reset();
    CHECK(undo.enabled());
    CHECK(undo.label() == "Undo Delete");
    CHECK(redo.label() == "Redo");
    CHECK(undo.trigger());
    CHECK(value == 1);  // b's Delete undone
    CHECK(redo.label() == "Redo Delete");
}

TEST_CASE("destroying the active binding while an older one lives leaves the commands base and disabled") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack a, b;
    int value = 0;
    pushAdd(a, value, 1, "Typing");
    pushAdd(b, value, 2, "Delete");
    auto older = wb::bindUndoCommands(a, undo, redo);
    {
        auto newer = wb::bindUndoCommands(b, undo, redo);
        REQUIRE(undo.label() == "Undo Delete");
    }
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    CHECK(undo.label() == "Undo");
    CHECK(redo.label() == "Redo");
    // The older binding stays inert: its stack's changes and the commands' triggers are ignored.
    pushAdd(a, value, 4, "More");
    CHECK_FALSE(undo.enabled());
    CHECK(undo.label() == "Undo");
    undo.setEnabled(true);
    CHECK(undo.trigger());
    CHECK(value == 7);
    CHECK(a.count() == 2);
    CHECK(a.index() == 2);
}

TEST_CASE("a bound command removed from its registry gets its base label back") {
    wb::Context ctx;
    auto undo = ctx.commands().add("undo", "Undo").shared_from_this();
    auto redo = ctx.commands().add("redo", "Redo").shared_from_this();
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, *undo, *redo);
    pushAdd(s, value, 1, "Move");
    REQUIRE(undo->label() == "Undo Move");
    CHECK(ctx.commands().remove("undo"));
    CHECK(undo->label() == "Undo");
    // Rebinding the removed command, or a new one in its place, does not stack prefixes.
    auto again = wb::bindUndoCommands(s, *undo, *redo);
    CHECK(undo->label() == "Undo Move");
    auto& fresh = ctx.commands().add("undo", "Undo");
    auto third = wb::bindUndoCommands(s, fresh, *redo);
    CHECK(fresh.label() == "Undo Move");
    CHECK(redo->label() == "Redo");
}

TEST_CASE("a throwing changed handler on Undo still releases Redo") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    pushAdd(s, value, 1, "Move");
    pushAdd(s, value, 2, "Other");
    s.undo();
    wb::ScopedConnection thrower;
    {
        auto b = wb::bindUndoCommands(s, undo, redo);
        REQUIRE(undo.enabled());
        REQUIRE(redo.enabled());
        thrower = undo.changed.connect([] { throw std::runtime_error("handler"); });
    }
    thrower.disconnect();
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    CHECK(undo.label() == "Undo");
    CHECK(redo.label() == "Redo");
}

TEST_CASE("destroyed is emitted first when the stack dies") {
    wb::Context ctx;
    auto& undo = ctx.commands().add("undo", "Undo");
    auto& redo = ctx.commands().add("redo", "Redo");
    auto s = std::make_unique<wb::UndoStack>();
    int value = 0;
    pushAdd(*s, value, 1, "Move");
    auto b = wb::bindUndoCommands(*s, undo, redo);
    int fired = 0;
    std::string seen;
    s->destroyed.connect([&] {
        ++fired;
        seen = undo.label();  // the bindings have not released the commands yet
    });
    s.reset();
    CHECK(fired == 1);
    CHECK(seen == "Undo Move");
    CHECK(undo.label() == "Undo");
    CHECK_FALSE(undo.enabled());
}

TEST_CASE("historyRevision counts moves through the history, not pushes") {
    wb::UndoStack s;
    int value = 0;
    CHECK(s.historyRevision() == 0);
    pushAdd(s, value, 1);
    pushAdd(s, value, 2);
    pushSet(s, value, 5);
    pushSet(s, value, 6);  // merged
    {
        auto m = s.macro("m");
        pushAdd(s, value, 3);
    }
    s.setClean();
    CHECK(s.historyRevision() == 0);
    s.undo();
    CHECK(s.historyRevision() == 1);
    s.redo();
    CHECK(s.historyRevision() == 2);
    s.redo();  // nothing to redo
    CHECK(s.historyRevision() == 2);
    s.undo();
    pushAdd(s, value, 4);  // drops a one-entry redo tail: index +1, count unchanged
    CHECK(s.historyRevision() == 3);
    s.setLimit(1);  // drops applied entries: the state is unchanged
    CHECK(s.historyRevision() == 3);
    s.clear();
    CHECK(s.historyRevision() == 4);
}
