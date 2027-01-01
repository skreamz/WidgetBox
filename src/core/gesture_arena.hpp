#pragma once
// Internal: a window's gesture arena (gesture.hpp, "Arbitration"). Window owns one, created at
// the first Down whose path holds a recogniser.
#include <cstdint>
#include <memory>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/gesture.hpp"

namespace wb::detail {

// A widget's recognisers, in attach order (Widget::gestures_).
struct GestureList {
    std::vector<std::unique_ptr<GestureRecognizer>> list;
};

class GestureArena {
public:
    explicit GestureArena(Window& w);
    ~GestureArena();
    GestureArena(const GestureArena&) = delete;
    GestureArena& operator=(const GestureArena&) = delete;

    // A recogniser with no pointer left and a deadline (a double tap between its taps): the
    // next Down resolves it (rule 3).
    bool pending() const;
    // A button-0 Down, before its dispatch, at its hit target (null for none): what is pending
    // and that the Down cannot reach fails, so what waits for it wins before the Down is
    // dispatched. User code.
    void beforeDown(const PointerEvent& e, Widget* target);
    // A button-0 Down, after its dispatch: resolves what waits with no pointer (rule 3), then
    // joins the enabled recognisers from target up to consumer (the root when null).
    void pointerDown(const PointerEvent& e, Widget& target, Widget* consumer);
    enum class Fed : std::uint8_t { Pass, Taken };
    // A Move, Up or Cancel, before its dispatch. Taken: a won (or ignored) pointer, not to be
    // dispatched. A Cancel here also serves a stale Down (routePointer).
    Fed pointerEvent(const PointerEvent& e);
    // A capture move or a drag took the pointer: every recogniser tracking it fails (a begun one
    // is Cancelled) and the arena forgets it.
    void claimed(std::uint64_t id, PointerType t);
    // onSubtreeUnavailable: the recognisers inside w stop silently; a pointer they won is
    // ignored until its Up, and one whose hit target is inside w is forgotten. Runs no user code.
    void dropIn(const Widget& w, bool silent);
    // pushModal: as dropIn for every recogniser outside the modal region. Runs no user code.
    void dropOutsideModal();
    // A recogniser destroyed or removed: it stops silently. Runs no user code.
    void detach(GestureRecognizer& r);
    // setEnabled(false): a begun recogniser is Cancelled, then it stops.
    void disable(GestureRecognizer& r);
    // suspend: begun recognisers are Cancelled, the others fail; every deadline goes, a
    // scheduled settle too. Every pointer is forgotten, a won one too (tracking() is false).
    void cancelAll();
    // Any pointer or recogniser in play.
    bool tracking() const { return !tracks_.empty() || !members_.empty(); }
    bool tracks(PointerType t, std::uint64_t id) const;
    // The window's touch hold (Layer 4b D2): whether a LongPressRecognizer still Possible or
    // begun tracks the pointer, so the app's long press wins over the hold. No user code.
    bool longPressTracks(PointerType t, std::uint64_t id) const;
    // Whether a drag press of the pointer is pending in w: the Context's, or a built-in touch
    // long-press drag on the path from its capturer up (an item view's row drag, as rule 7; a
    // tab bar's reorder or drag out; a table header's column drag). No user code.
    static bool dragPressPending(Window& w, PointerType t, std::uint64_t id);
    // The hold's claim (rule 6's forget): every ScrollArea from w up to the root forgets the
    // pointer. No user code.
    static void forgetInScrollAreas(Widget& w, PointerType t, std::uint64_t id);
    // A handler hold's rule 7: the built-in touch long-press drags of the pointer from w up to
    // the root (an item view's row drag, a tab bar's or a table header's press drag) are
    // forgotten. No user code.
    static void dropDragPresses(Widget& w, PointerType t, std::uint64_t id);
    // The press of that pointer is over for w and its ancestors, up to but not including `stop`:
    // its capture was dropped, went elsewhere or ended. The item views and text editors among them,
    // which may not have heard of it (a child held it), keep nothing of it. No user code.
    static void forgetPresses(Widget& w, PointerType t, std::uint64_t id, const Widget* stop = nullptr);

    // The recogniser's requests (GestureRecognizer's protected calls).
    void requestWin(GestureRecognizer& r, bool continuous);
    void requestChange(GestureRecognizer& r);
    void requestEnd(GestureRecognizer& r);
    void requestFail(GestureRecognizer& r);
    void deadline(GestureRecognizer& r);

private:
    struct Busy;
    struct Track {
        PointerType type;
        std::uint64_t id;
        Widget* target;  // the Down's hit target; null once it became unavailable
        Vec2 pos;        // the last position, window layout units
        bool won = false;
        bool ignored = false;  // won, and its winners stopped: Taken until its Up
    };
    enum class Block : std::uint8_t { Clear, Waits, Lost };

    Context& ctx() const;
    Track* find(PointerType t, std::uint64_t id);
    void eraseTrack(PointerType t, std::uint64_t id);
    void addMember(GestureRecognizer& r);
    void removeMember(GestureRecognizer& r);
    void leave(GestureRecognizer& r);
    void join(GestureRecognizer& r, const PointerEvent& e, Widget& target, bool& joined);
    // Rule 6: every ScrollArea from r's widget up to the root forgets r's pointers.
    static void forgetInScrollAreas(const GestureRecognizer& r);
    bool reaches(const GestureRecognizer& r, const PointerEvent& e, const Widget& target,
                 const Widget* consumer) const;
    // Offers a Move or Up of a tracked pointer to its live recognisers, in order. Rule 7: the
    // built-ins take their turns among them (builtInTakes).
    void offer(const PointerEvent& e);
    // The widget holding the pointer's capture, or null. No user code.
    Widget* capturer(PointerType t, std::uint64_t id);
    // Rule 7: a built-in on the Move's dispatch path from the capturer up to r's widget
    // (inclusive) takes this Move: a ScrollArea whose panWouldStart, or the drag press's source
    // whose dragPressWouldStart. r and the recognisers further out are then not offered it; the
    // dispatch lets the built-in claim the pointer. No user code.
    bool builtInTakes(const PointerEvent& e, const GestureRecognizer& r);
    // Rule 7: a long press yields at its deadline to a drag press (the Context's, or an item
    // view's touch row drag) of one of its pointers whose source is strictly inside its widget.
    // No user code.
    bool innerDragPending(const GestureRecognizer& r);
    // A pointer that ends other than by its Up (a Cancel, a claim): begun recognisers are
    // Cancelled, the others fail, and every recogniser lets it go.
    void cancelPointer(PointerType t, std::uint64_t id);
    void markFailed(GestureRecognizer& r);
    void cancelBegun(GestureRecognizer& r);
    void notify(GestureRecognizer& r, GestureState s);
    Block blockOf(const GestureRecognizer& r) const;
    void win(GestureRecognizer& r, bool continuous);
    // Waiting recognisers whose blockers resolved win (or fail). User code.
    void settle();
    // Recognisers with no pointer, nothing waiting and no deadline go back to Possible and
    // leave; tracks no recogniser holds go (a won one stays, ignored, until its Up). No user
    // code.
    void tidy();
    // The silent stop of dropIn, dropOutsideModal and detach.
    template <class Gone>
    void dropWhere(Gone gone);
    // After a silent stop: a won pointer left with no live recogniser is ignored until its Up;
    // then tidy, and a settle is scheduled for what waits.
    void afterStop();
    // A settle in the next update, for waiters whose blocker stopped where no user code may run.
    void scheduleSettle();

    Window& win_;
    // The recognisers in play, in join order (innermost first per Down; attach order within a
    // widget). Entries go null while busy and are erased after. Both vectors keep capacity.
    std::vector<GestureRecognizer*> members_;
    std::vector<Track> tracks_;
    int busy_ = 0;
    bool skippedWaiter_ = false;  // pointerDown: join passed over a waiter from an earlier Down
    TimerId settleTimer_{};
};

}  // namespace wb::detail
