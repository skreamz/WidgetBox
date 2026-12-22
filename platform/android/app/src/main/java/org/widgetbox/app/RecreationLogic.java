package org.widgetbox.app;

/**
 * The decisions WidgetBoxActivity makes about SDL's lifecycle queue around an activity
 * re-creation, as plain functions of SDL's native state (SDLActivity.NativeState), so a host test
 * models them against SDL's queue (tests/mobile/recreation/RecreationModelTest.java). No Android
 * dependency.
 *
 * SDL's queue (SDL 3.4.18, Android_SendLifecycleEvent): nativePause removes a queued RESUME (no
 * signal) or queues a PAUSE (signalled); nativeResume removes a queued PAUSE (no signal) or queues
 * a RESUME (signalled). The host blocked in SDL's pause wakes only for an event; SDL's wake event
 * does not end the pause. With minSdk 26 SDL sends its pause from onStop and its resume once the
 * surface is ready, and drops a transition to the state it is already in.
 */
final class RecreationLogic {
    private RecreationLogic() {}

    /** SDLActivity.NativeState, as far as these decisions read it. */
    enum Sdl { INIT, RESUMED, PAUSED }

    /**
     * onPause of an activity about to be re-created: send SDL a resume after the park request?
     * Yes unless SDL resumed this activity: the host may be inside SDL's pause (INIT: a kept
     * activity before its surface, whose onCreate queued a pause; PAUSED: SDL paused it).
     */
    static boolean resumeInPause(Sdl s) {
        return s != Sdl.RESUMED;
    }

    /**
     * After onPause: is SDL's own pause still to come and to wait in the queue for the new
     * onCreate? When the host parked, and SDL's state is not PAUSED already (onStop's transition
     * to PAUSED then queues it; a repeat is dropped).
     */
    static boolean pausePending(boolean parked, Sdl s) {
        return parked && s != Sdl.PAUSED;
    }

    /**
     * After onPause: did it leave the host resumed with no pause to follow? The park failed (timed
     * out) after onPause sent the resume while SDL was PAUSED: the host took that resume (or it
     * waits in the queue for it), and onStop sends no pause (the state stays PAUSED). onDestroy
     * then must not send another resume, which nothing would consume and which the new onCreate's
     * accounting would cancel in place of queueing its pause.
     */
    static boolean resumedWithNoPauseToCome(boolean parked, boolean resumeSent, Sdl s) {
        return !parked && resumeSent && s == Sdl.PAUSED;
    }

    /**
     * onDestroy of an activity re-created without a park in onPause: send SDL a resume after the
     * park request? When SDL is PAUSED (the host may be blocked in its pause), unless onPause
     * already sent one with no pause since (resumedWithNoPauseToCome).
     */
    static boolean resumeInDestroy(Sdl s, boolean resumedWithNoPauseToCome) {
        return s == Sdl.PAUSED && !resumedWithNoPauseToCome;
    }
}
