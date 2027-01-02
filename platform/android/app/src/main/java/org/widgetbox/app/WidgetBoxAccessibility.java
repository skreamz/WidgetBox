package org.widgetbox.app;

import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewParent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction;
import android.view.accessibility.AccessibilityNodeProvider;

import java.util.List;

/**
 * The accessibility node provider of a WidgetBoxSurface (Layer 4e): TalkBack, UiAutomation and
 * every other accessibility service see the widgets of the SDL window as virtual views of the
 * surface. Each virtual view is a node of the window's accessibility snapshot, which the native
 * host thread publishes at each accessibility flush (src/native/access_snapshot.hpp); this class
 * reads the latest one through WidgetBoxNative's a11y natives on the UI thread and posts the
 * actions a service asks for, which the host applies at its next poll. It never waits for the host.
 *
 * The host view stands for the window's root node: its virtual children are the root's children.
 * A node the latest snapshot does not have (yet) gives null; the content-changed event that
 * follows each publish makes a service ask again. The provider keeps no native state: it reads
 * WidgetBoxNative's current handle at each call, so the surface an activity re-creation builds
 * works at once. Accessibility focus (which node a service's cursor is on) and the node a finger
 * hovers are its own, per surface.
 */
final class WidgetBoxAccessibility extends AccessibilityNodeProvider {
    private static final int INVALID_ID = Integer.MIN_VALUE;

    // The packed node of WidgetBoxNative.a11yNode (src/native/access_snapshot.hpp, android_node).
    static final int N_PARENT = 0;
    static final int N_ROLE = 1;
    static final int N_FLAGS = 2;
    static final int N_ACTIONS = 3;
    static final int N_LEFT = 4;
    static final int N_TOP = 5;
    static final int N_RIGHT = 6;
    static final int N_BOTTOM = 7;
    static final int N_ROW_COUNT = 8;
    static final int N_COLUMN_COUNT = 9;
    static final int N_ROW_INDEX = 10;
    static final int N_COLUMN_INDEX = 11;
    static final int N_SELECTION_START = 12;
    static final int N_SELECTION_END = 13;
    static final int N_LIVE = 14;
    static final int N_LABELED_BY = 15;
    static final int N_MAX_LENGTH = 16;
    static final int N_SIZE = 17;

    // Its flags (android_flag).
    static final int F_DISABLED = 1;
    static final int F_FOCUSABLE = 1 << 1;
    static final int F_FOCUSED = 1 << 2;
    static final int F_CHECKABLE = 1 << 3;
    static final int F_CHECKED = 1 << 4;
    static final int F_SELECTED = 1 << 7;
    static final int F_READ_ONLY = 1 << 10;
    static final int F_PASSWORD = 1 << 12;
    static final int F_MULTILINE = 1 << 13;
    static final int F_INVALID = 1 << 14;
    static final int F_EDITABLE_TEXT = 1 << 16;
    static final int F_IMAGE = 1 << 17;
    static final int F_HEADER = 1 << 18;
    static final int F_RANGE = 1 << 19;

    // The kinds of WidgetBoxNative.a11yEvents (wb::AccessEvent::Kind).
    static final int E_TREE = 0;
    static final int E_NODE = 1;
    static final int E_VALUE = 2;
    static final int E_FOCUS = 3;
    static final int E_ANNOUNCEMENT = 4;
    static final int E_SCREEN = 5;

    // The texts of WidgetBoxNative.a11yText (1, the description alone, is not used: the hint has it).
    private static final int T_NAME = 0;
    private static final int T_VALUE = 2;
    private static final int T_CLASS = 3;
    private static final int T_HINT = 4;
    private static final int T_ROLE_DESCRIPTION = 5;

    // The extra TalkBack reads a role description from (AccessibilityNodeInfoCompat.setRoleDescription
    // writes the same one): the framework has no setter for it.
    private static final String EXTRA_ROLE_DESCRIPTION = "AccessibilityNodeInfo.roleDescription";

    private final View mHost;
    private final AccessibilityManager mManager;
    private int mAccessibilityFocused = INVALID_ID;
    private int mHovered = INVALID_ID;

    WidgetBoxAccessibility(View host) {
        mHost = host;
        mManager = (AccessibilityManager) host.getContext().getSystemService(android.content.Context.ACCESSIBILITY_SERVICE);
    }

    private boolean enabled() {
        return mManager != null && mManager.isEnabled();
    }

    @Override
    @SuppressWarnings("deprecation")
    public AccessibilityNodeInfo createAccessibilityNodeInfo(int virtualViewId) {
        final long ptr = WidgetBoxNative.a11yPtr();
        if (virtualViewId == HOST_VIEW_ID) {
            AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain(mHost);
            mHost.onInitializeAccessibilityNodeInfo(info);
            int[] children = ptr != 0 ? WidgetBoxNative.a11yChildren(ptr, HOST_VIEW_ID) : null;
            if (children != null)
                for (int c : children) info.addChild(mHost, c);
            return info;
        }
        if (ptr == 0) return null;
        final int[] n = WidgetBoxNative.a11yNode(ptr, virtualViewId);
        final String[] t = WidgetBoxNative.a11yText(ptr, virtualViewId);
        if (n == null || n.length < N_SIZE || t == null || t.length < 6) return null;
        final int flags = n[N_FLAGS];

        AccessibilityNodeInfo info = AccessibilityNodeInfo.obtain(mHost, virtualViewId);
        info.setPackageName(mHost.getContext().getPackageName());
        info.setClassName(t[T_CLASS]);
        if (n[N_PARENT] == HOST_VIEW_ID) info.setParent(mHost);
        else info.setParent(mHost, n[N_PARENT]);
        int[] children = WidgetBoxNative.a11yChildren(ptr, virtualViewId);
        if (children != null)
            for (int c : children) info.addChild(mHost, c);

        // The label that names it (Widget::setLabeledBy), another virtual view.
        if (n[N_LABELED_BY] != HOST_VIEW_ID) info.setLabeledBy(mHost, n[N_LABELED_BY]);

        // Texts: an editable field's text is its value, and its name the hint; an image's name is
        // its content description; any other node's text is its name, and its value the state
        // description (API 30+). The description is the hint where the hint is free, and follows the
        // name in an editable field's (the native side joins them, in the app's language).
        final String name = t[T_NAME], value = t[T_VALUE], hint = t[T_HINT];
        if (!hint.isEmpty()) info.setHintText(hint);
        if ((flags & F_EDITABLE_TEXT) != 0) {
            info.setText(value);
            info.setEditable((flags & F_READ_ONLY) == 0);
            info.setMultiLine((flags & F_MULTILINE) != 0);
            if (n[N_SELECTION_START] >= 0 && n[N_SELECTION_END] >= 0)
                info.setTextSelection(n[N_SELECTION_START], n[N_SELECTION_END]);
        } else {
            if ((flags & F_IMAGE) != 0) info.setContentDescription(name);
            else if (!name.isEmpty()) info.setText(name);
            if (!value.isEmpty() && Build.VERSION.SDK_INT >= 30) Api30.setStateDescription(info, value);
        }
        // Characters as the user sees them (an emoji is one), where Android's own fields count UTF-16
        // units. It is only told to the screen reader: the native side keeps the limit. -1: none.
        info.setMaxTextLength(n[N_MAX_LENGTH]);
        info.setPassword((flags & F_PASSWORD) != 0);
        info.setContentInvalid((flags & F_INVALID) != 0);
        info.setCheckable((flags & F_CHECKABLE) != 0);
        info.setChecked((flags & F_CHECKED) != 0);
        info.setEnabled((flags & F_DISABLED) == 0);
        info.setFocusable((flags & F_FOCUSABLE) != 0);
        info.setFocused((flags & F_FOCUSED) != 0);
        info.setSelected((flags & F_SELECTED) != 0);
        if (Build.VERSION.SDK_INT >= 28 && (flags & F_HEADER) != 0) Api28.setHeading(info);
        // A link: Android has no class or flag for one.
        if (!t[T_ROLE_DESCRIPTION].isEmpty())
            info.getExtras().putCharSequence(EXTRA_ROLE_DESCRIPTION, t[T_ROLE_DESCRIPTION]);

        if ((flags & F_RANGE) != 0) {
            float[] r = WidgetBoxNative.a11yRange(ptr, virtualViewId);
            if (r != null && r.length >= 3)
                info.setRangeInfo(AccessibilityNodeInfo.RangeInfo.obtain(
                        AccessibilityNodeInfo.RangeInfo.RANGE_TYPE_FLOAT, r[0], r[1], r[2]));
        }
        if (n[N_ROW_COUNT] >= 0 || n[N_COLUMN_COUNT] >= 0)
            info.setCollectionInfo(AccessibilityNodeInfo.CollectionInfo.obtain(
                    n[N_ROW_COUNT] >= 0 ? n[N_ROW_COUNT] : 1, n[N_COLUMN_COUNT] >= 0 ? n[N_COLUMN_COUNT] : 1, false));
        if (n[N_ROW_INDEX] >= 0 || n[N_COLUMN_INDEX] >= 0)
            info.setCollectionItemInfo(AccessibilityNodeInfo.CollectionItemInfo.obtain(
                    Math.max(n[N_ROW_INDEX], 0), 1, Math.max(n[N_COLUMN_INDEX], 0), 1,
                    (flags & F_HEADER) != 0, (flags & F_SELECTED) != 0));
        if (n[N_LIVE] == 1) info.setLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        else if (n[N_LIVE] == 2) info.setLiveRegion(View.ACCESSIBILITY_LIVE_REGION_ASSERTIVE);

        // Bounds: the snapshot's are the window's pixels, which are the surface's.
        Rect local = new Rect(n[N_LEFT], n[N_TOP], n[N_RIGHT], n[N_BOTTOM]);
        Rect inParent = new Rect(local);
        if (n[N_PARENT] != HOST_VIEW_ID) {
            int[] p = WidgetBoxNative.a11yNode(ptr, n[N_PARENT]);
            if (p != null && p.length >= N_SIZE) inParent.offset(-p[N_LEFT], -p[N_TOP]);
        }
        info.setBoundsInParent(inParent);
        int[] at = new int[2];
        mHost.getLocationOnScreen(at);
        Rect screen = new Rect(local);
        screen.offset(at[0], at[1]);
        info.setBoundsInScreen(screen);
        Rect host = new Rect(at[0], at[1], at[0] + mHost.getWidth(), at[1] + mHost.getHeight());
        info.setVisibleToUser(mHost.isShown() && Rect.intersects(screen, host));

        final int actions = n[N_ACTIONS];
        for (int bit = 1; bit != 0; bit <<= 1)
            if ((actions & bit) != 0) {
                AccessibilityAction a = bit == ACTION_REFRESH || bit == ACTION_EDIT
                        ? customAction(ptr, bit) : standardAction(bit);
                if (a != null) info.addAction(a);
            }
        info.setClickable((actions & AccessibilityNodeInfo.ACTION_CLICK) != 0);
        info.setLongClickable((actions & AccessibilityNodeInfo.ACTION_LONG_CLICK) != 0);
        info.setScrollable((actions & (AccessibilityNodeInfo.ACTION_SCROLL_FORWARD
                | AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD)) != 0);
        if (mAccessibilityFocused == virtualViewId) {
            info.setAccessibilityFocused(true);
            info.addAction(AccessibilityAction.ACTION_CLEAR_ACCESSIBILITY_FOCUS);
        } else {
            info.addAction(AccessibilityAction.ACTION_ACCESSIBILITY_FOCUS);
        }
        return info;
    }

    // Refresh and Edit (android_action::kRefresh and kEdit): no standard action has them, so each is
    // a custom one whose id is that bit; performAction hands the id to the native side like any other.
    // The label is read each time: the app can change its language while it runs. Null when there is
    // none (the snapshot went meanwhile): the node is then built without the action.
    static final int ACTION_REFRESH = 0x40000000;
    static final int ACTION_EDIT = 0x20000000;
    private static AccessibilityAction customAction(long ptr, int bit) {
        final String label = WidgetBoxNative.a11yActionLabel(ptr, bit);
        return label != null ? new AccessibilityAction(bit, label) : null;
    }

    // The AccessibilityAction of an ACTION_* bit the native side gives (androidActions).
    private static AccessibilityAction standardAction(int bit) {
        switch (bit) {
            case AccessibilityNodeInfo.ACTION_FOCUS: return AccessibilityAction.ACTION_FOCUS;
            case AccessibilityNodeInfo.ACTION_CLICK: return AccessibilityAction.ACTION_CLICK;
            case AccessibilityNodeInfo.ACTION_LONG_CLICK: return AccessibilityAction.ACTION_LONG_CLICK;
            case AccessibilityNodeInfo.ACTION_SCROLL_FORWARD: return AccessibilityAction.ACTION_SCROLL_FORWARD;
            case AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD: return AccessibilityAction.ACTION_SCROLL_BACKWARD;
            case AccessibilityNodeInfo.ACTION_SET_SELECTION: return AccessibilityAction.ACTION_SET_SELECTION;
            case AccessibilityNodeInfo.ACTION_EXPAND: return AccessibilityAction.ACTION_EXPAND;
            case AccessibilityNodeInfo.ACTION_COLLAPSE: return AccessibilityAction.ACTION_COLLAPSE;
            case AccessibilityNodeInfo.ACTION_DISMISS: return AccessibilityAction.ACTION_DISMISS;
            case AccessibilityNodeInfo.ACTION_SET_TEXT: return AccessibilityAction.ACTION_SET_TEXT;
            default: return null;
        }
    }

    @Override
    public boolean performAction(int virtualViewId, int action, Bundle arguments) {
        if (virtualViewId == HOST_VIEW_ID) return mHost.performAccessibilityAction(action, arguments);
        final long ptr = WidgetBoxNative.a11yPtr();
        if (ptr == 0) return false;
        switch (action) {
            case AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS:
                if (mAccessibilityFocused == virtualViewId || !enabled()) return false;
                if (WidgetBoxNative.a11yNode(ptr, virtualViewId) == null) return false;
                if (mAccessibilityFocused != INVALID_ID) clearAccessibilityFocus(mAccessibilityFocused);
                mAccessibilityFocused = virtualViewId;
                mHost.invalidate();
                sendEventForVirtualView(virtualViewId, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED, 0);
                return true;
            case AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS:
                if (mAccessibilityFocused != virtualViewId) return false;
                clearAccessibilityFocus(virtualViewId);
                return true;
            default:
                break;
        }
        String text = null;
        int start = -1, end = -1;
        if (arguments != null) {
            CharSequence cs = arguments.getCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE);
            if (cs != null) text = cs.toString();
            start = arguments.getInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_START_INT, -1);
            end = arguments.getInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_END_INT, -1);
        }
        // True when the snapshot has the node and it lists the action: the host runs it at its
        // next poll.
        return WidgetBoxNative.a11yAction(ptr, virtualViewId, action, text, start, end);
    }

    private void clearAccessibilityFocus(int virtualViewId) {
        mAccessibilityFocused = INVALID_ID;
        mHost.invalidate();
        sendEventForVirtualView(virtualViewId, AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUS_CLEARED, 0);
    }

    @Override
    public AccessibilityNodeInfo findFocus(int focus) {
        if (focus == AccessibilityNodeInfo.FOCUS_ACCESSIBILITY)
            return mAccessibilityFocused != INVALID_ID ? createAccessibilityNodeInfo(mAccessibilityFocused) : null;
        if (focus == AccessibilityNodeInfo.FOCUS_INPUT) {
            final long ptr = WidgetBoxNative.a11yPtr();
            final int id = ptr != 0 ? WidgetBoxNative.a11yFocus(ptr) : HOST_VIEW_ID;
            return id != HOST_VIEW_ID ? createAccessibilityNodeInfo(id) : null;
        }
        return null;
    }

    /**
     * The surface's dispatchHoverEvent: while touch exploration is on, a finger's hover is hit
     * tested against the snapshot and the hovered virtual view gets TYPE_VIEW_HOVER_ENTER (and the
     * one before it TYPE_VIEW_HOVER_EXIT). Returns false for anything else (the surface then calls
     * super): a mouse's hover goes to SDL's own listener.
     */
    boolean dispatchHoverEvent(MotionEvent event) {
        if (!enabled() || !mManager.isTouchExplorationEnabled()) return false;
        if (event.getPointerCount() < 1 || event.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE) return false;
        final long ptr = WidgetBoxNative.a11yPtr();
        if (ptr == 0) return false;
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE: {
                int id = WidgetBoxNative.a11yHit(ptr, (int) event.getX(), (int) event.getY());
                if (id == HOST_VIEW_ID) id = INVALID_ID;
                updateHovered(id);
                return id != INVALID_ID;
            }
            case MotionEvent.ACTION_HOVER_EXIT:
                if (mHovered == INVALID_ID) return false;
                updateHovered(INVALID_ID);
                return true;
            default:
                return false;
        }
    }

    private void updateHovered(int id) {
        if (id == mHovered) return;
        final int previous = mHovered;
        mHovered = id;
        if (id != INVALID_ID) sendEventForVirtualView(id, AccessibilityEvent.TYPE_VIEW_HOVER_ENTER, 0);
        if (previous != INVALID_ID) sendEventForVirtualView(previous, AccessibilityEvent.TYPE_VIEW_HOVER_EXIT, 0);
    }

    /**
     * One flush's events (WidgetBoxNative.a11yEvents, on the UI thread), in order: Tree and Node
     * changes are TYPE_WINDOW_CONTENT_CHANGED of the subtree, a Value change of the text; a focus
     * change TYPE_VIEW_FOCUSED; an announcement announceForAccessibility; a screen change
     * TYPE_WINDOW_STATE_CHANGED. A virtual id of -1 is the host view, which stands for the window's
     * root (the native side names the root -1): a Tree, Node or Value change of it is the host's
     * content change; a focus change to it (or to none) is dropped, since the host view's own input
     * focus is the SDL surface's and a service reads the input focus through findFocus; a screen
     * change is always the host's; an announcement names no node.
     */
    @SuppressWarnings("deprecation")
    void onEvents(int[] kinds, int[] ids, String[] texts) {
        if (!enabled()) return;
        final int count = Math.min(kinds.length, ids.length);
        boolean treeChanged = false;
        for (int i = 0; i < count; ++i) {
            final int id = ids[i];
            switch (kinds[i]) {
                case E_TREE:
                    treeChanged = true;
                    sendEventForVirtualView(id, AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED,
                            AccessibilityEvent.CONTENT_CHANGE_TYPE_SUBTREE);
                    break;
                case E_NODE:
                    sendEventForVirtualView(id, AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED,
                            AccessibilityEvent.CONTENT_CHANGE_TYPE_SUBTREE);
                    break;
                case E_VALUE:
                    sendEventForVirtualView(id, AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED,
                            AccessibilityEvent.CONTENT_CHANGE_TYPE_TEXT);
                    break;
                case E_FOCUS:
                    if (id != HOST_VIEW_ID) sendEventForVirtualView(id, AccessibilityEvent.TYPE_VIEW_FOCUSED, 0);
                    break;
                case E_ANNOUNCEMENT:
                    if (texts != null && i < texts.length && texts[i] != null && !texts[i].isEmpty())
                        mHost.announceForAccessibility(texts[i]);
                    break;
                case E_SCREEN:
                    sendEventForVirtualView(HOST_VIEW_ID, AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED, 0);
                    break;
                default:
                    break;
            }
        }
        if (treeChanged) forgetVanished();
    }

    // After a tree change: the accessibility focus and the hover leave nodes that went.
    private void forgetVanished() {
        final long ptr = WidgetBoxNative.a11yPtr();
        if (ptr == 0) return;
        if (mAccessibilityFocused != INVALID_ID && WidgetBoxNative.a11yNode(ptr, mAccessibilityFocused) == null)
            mAccessibilityFocused = INVALID_ID;
        if (mHovered != INVALID_ID && WidgetBoxNative.a11yNode(ptr, mHovered) == null) mHovered = INVALID_ID;
    }

    @SuppressWarnings("deprecation")
    private boolean sendEventForVirtualView(int virtualViewId, int type, int contentChanges) {
        if (!enabled()) return false;
        ViewParent parent = mHost.getParent();
        if (parent == null) return false;
        AccessibilityEvent event = AccessibilityEvent.obtain(type);
        if (virtualViewId == HOST_VIEW_ID) {
            mHost.onInitializeAccessibilityEvent(event);
        } else {
            event.setPackageName(mHost.getContext().getPackageName());
            event.setSource(mHost, virtualViewId);
            event.setEnabled(true);
            final long ptr = WidgetBoxNative.a11yPtr();
            String[] t = ptr != 0 ? WidgetBoxNative.a11yText(ptr, virtualViewId) : null;
            if (t != null && t.length >= 4) {
                event.setClassName(t[T_CLASS]);
                List<CharSequence> text = event.getText();
                if (!t[T_NAME].isEmpty()) text.add(t[T_NAME]);
                if (!t[T_VALUE].isEmpty()) text.add(t[T_VALUE]);
            }
        }
        if (type == AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED) event.setContentChangeTypes(contentChanges);
        return parent.requestSendAccessibilityEvent(mHost, event);
    }

    // API 28+ code, in a class of its own so older devices never load it.
    private static final class Api28 {
        static void setHeading(AccessibilityNodeInfo info) {
            info.setHeading(true);
        }
    }

    // API 30+ code.
    private static final class Api30 {
        static void setStateDescription(AccessibilityNodeInfo info, CharSequence s) {
            info.setStateDescription(s);
        }
    }
}
