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
    s.undo();
    pushAdd(s, value, 1);
    s.undo();
    pushAdd(s, value, 2);
    CHECK(undo.enabled());
    s.undo();
    CHECK(undo.enabled() == false);
    CHECK(redo.enabled());
    pushAdd(s, value, 3);
    s.undo();
    CHECK(redo.enabled());
    s.beginMacro("m");
    CHECK_FALSE(undo.enabled());
    CHECK_FALSE(redo.enabled());
    s.endMacro();
    CHECK(redo.enabled());
    s.redo();
    s.beginMacro("m");
    CHECK_FALSE(undo.enabled());
    s.endMacro();
    CHECK(undo.enabled());
}

TEST_CASE("a binding whose command is removed does nothing") {
    wb::Context ctx;
    ctx.commands().add("undo", "Undo");
    ctx.commands().add("redo", "Redo");
    wb::UndoStack s;
    int value = 0;
    auto b = wb::bindUndoCommands(s, *ctx.commands().find("undo"), *ctx.commands().find("redo"));
    CHECK(ctx.commands().remove("undo"));
    pushAdd(s, value, 1);
    s.undo();
    auto* redo = ctx.commands().find("redo");
    REQUIRE(redo);
    CHECK(redo->enabled());
    CHECK(ctx.commands().remove("redo"));
    pushAdd(s, value, 1);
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
