package org.widgetbox.app;

import java.util.ArrayList;
import java.util.List;

/**
 * A host model of an Android activity re-creation against SDL 3.4.18's lifecycle queue, for
 * WidgetBoxActivity's decisions (RecreationLogic, compiled with this file; ctest
 * widgetbox_recreation_model). It models:
 *  - SDL's queue and semaphore: nativePause removes a queued RESUME or queues a counted PAUSE,
 *    nativeResume removes a queued PAUSE or queues a counted RESUME; a new activity's
 *    nativeSetupJNI starts a new semaphore at 0 and keeps the queue;
 *  - SDL's Java state (handleNativeState with minSdk 26): the pause from onStop, the resume once
 *    the surface is ready, a repeated state dropped;
 *  - the host thread: in SDL's pause it only takes events (a RESUME ends the pause); running, it
 *    pumps the queue, then reaches poll(), where it parks when asked, else draws. A slow host
 *    takes its events but does not reach poll() before the park times out, and later reaches
 *    poll() without pumping first;
 *  - WidgetBoxActivity's onPause, onStop, onDestroy and onCreate (its accounting), and the release.
 * Each scenario checks that every re-creation keeps the host (it parks) and that the released host
 * draws nothing before the new surface's resume (it waits in SDL's pause).
 */
public final class RecreationModelTest {
    static final class Queue {
        final List<Character> q = new ArrayList<>();
        int count;

        void pause() {
            if (q.remove(Character.valueOf('R'))) return;
            q.add('P');
            ++count;
        }

        void resume() {
            if (q.remove(Character.valueOf('P'))) return;
            q.add('R');
            ++count;
        }

        // A counted take: null when the semaphore is 0 (the host blocks), ' ' for a spare count.
        Character take() {
            if (count == 0) return null;
            --count;
            return q.isEmpty() ? ' ' : q.remove(0);
        }
    }

    static final class Host {
        boolean paused, parked, requested, atPoll, drewSinceRelease;

        void run(Queue s, boolean slow) {
            while (!parked) {
                if (paused) {
                    Character e = s.take();
                    if (e == null) return;  // blocked in SDL's pause
                    if (e == 'R') paused = false;
                    continue;
                }
                if (!atPoll) {
                    Character e;
                    while (!paused && (e = s.take()) != null) {
                        if (e == 'P') paused = true;
                        if (e == 'R') paused = false;
                    }
                    if (paused) continue;
                    if (slow) {
                        atPoll = true;  // pumped; poll() comes after the park timed out
                        return;
                    }
                }
                atPoll = false;
                if (requested) {
                    parked = true;
                    return;
                }
                drewSinceRelease = true;  // a frame
                return;
            }
        }
    }

    interface DestroyDecision {
        boolean resume(RecreationLogic.Sdl s, boolean resumedNoPause);
    }

    static final class World {
        final Queue q = new Queue();
        final Host host = new Host();
        RecreationLogic.Sdl sdl = RecreationLogic.Sdl.RESUMED;
        boolean hostParked, pausePending, resumedNoPause, ended;
        DestroyDecision destroyDecision = RecreationLogic::resumeInDestroy;

        // WidgetBoxNative.recreationStarting: request, resume first, await (slow: times out).
        boolean[] recreationStarting(boolean resume, boolean slow) {
            host.requested = true;
            if (resume) q.resume();
            host.run(q, slow);
            if (!host.parked) host.requested = false;
            return new boolean[] {host.parked, resume};
        }

        void onPauseChanging(boolean slow) {
            boolean resume = RecreationLogic.resumeInPause(sdl);
            boolean[] r = recreationStarting(resume, slow);
            hostParked = r[0];
            pausePending = RecreationLogic.pausePending(hostParked, sdl);
            resumedNoPause = RecreationLogic.resumedWithNoPauseToCome(hostParked, r[1], sdl);
        }

        void onStop() {
            if (sdl != RecreationLogic.Sdl.PAUSED) {
                sdl = RecreationLogic.Sdl.PAUSED;
                q.pause();
            }
            // A host still in its slow frame (between its pump and poll()) is not run here: onStop
            // follows the timed-out onPause at once.
            if (!host.parked && !host.atPoll) host.run(q, false);
        }

        void onDestroyChanging(boolean slow) {
            if (!hostParked) {
                hostParked = recreationStarting(destroyDecision.resume(sdl, resumedNoPause), slow)[0];
                pausePending = false;
            }
            if (!hostParked) ended = true;  // SDL's quit: the app ends
        }

        void onCreateKept() {
            q.count = 0;  // nativeSetupJNI: a new semaphore, the same queue
            if (pausePending) q.resume();
            for (int i = 0; i < 2; ++i) {
                q.pause();
                q.resume();
            }
            q.pause();
            sdl = RecreationLogic.Sdl.INIT;
            hostParked = pausePending = resumedNoPause = false;
            // onActivity: the release.
            host.parked = false;
            host.requested = false;
            host.drewSinceRelease = false;
        }

        void hostRuns() {
            host.run(q, false);
        }

        // The new surface is ready: SDL's resume.
        void surface() {
            if (sdl != RecreationLogic.Sdl.RESUMED) {
                sdl = RecreationLogic.Sdl.RESUMED;
                q.resume();
            }
            host.run(q, false);
        }

        // HOME: onPause (not changing) does nothing with minSdk 26; onStop pauses SDL.
        void home() {
            onStop();
        }

        void recreate(boolean slowPause, boolean slowDestroy) {
            onPauseChanging(slowPause);
            onStop();
            onDestroyChanging(slowDestroy);
        }
    }

    static int failures;

    static void check(boolean ok, String scenario, String what) {
        if (!ok) {
            ++failures;
            System.out.println("FAIL " + scenario + ": " + what);
        }
    }

    // After a kept re-creation: the host was kept, and once released it waits in SDL's pause and
    // draws nothing until the new surface's resume, then draws. Null when so, else what is wrong.
    static String kept(World w) {
        if (w.ended) return "the re-creation ended the app (the host did not park)";
        w.onCreateKept();
        w.hostRuns();
        if (w.host.drewSinceRelease) return "the released host drew before the new surface";
        if (!w.host.paused) return "the released host is not in SDL's pause";
        w.surface();
        if (w.host.paused || !w.host.drewSinceRelease) return "the host does not draw after the surface";
        return null;
    }

    static void checkKept(World w, String scenario) {
        String wrong = kept(w);
        check(wrong == null, scenario, wrong);
    }

    public static void main(String[] args) {
        // 1. One re-creation of a resumed activity.
        World w = new World();
        w.hostRuns();
        w.recreate(false, false);
        checkKept(w, "single");

        // 2. Two back to back: the second before the new surface, the host already in SDL's pause.
        w = new World();
        w.hostRuns();
        w.recreate(false, false);
        check(!w.ended, "back to back", "the first re-creation ended the app");
        w.onCreateKept();
        w.hostRuns();
        w.recreate(false, false);
        checkKept(w, "back to back (host in the pause)");

        // 3. Two back to back, the host released but not yet run (it has not taken the pause).
        w = new World();
        w.hostRuns();
        w.recreate(false, false);
        w.onCreateKept();
        w.recreate(false, false);
        checkKept(w, "back to back (pause not taken)");

        // 4. HOME, then a re-creation as the app comes back, before its surface (SDL PAUSED).
        w = new World();
        w.hostRuns();
        w.home();
        w.recreate(false, false);
        checkKept(w, "after HOME");

        // 5. As 4, but the park in onPause times out (a slow host) and onDestroy parks it (M1).
        w = new World();
        w.hostRuns();
        w.home();
        w.recreate(true, false);
        checkKept(w, "after HOME, onPause's park timed out");

        // 5b. The same with onDestroy resuming whenever SDL is PAUSED (before M1's fix): the
        // stray resume makes the released host draw before the new surface. The model sees it.
        w = new World();
        w.destroyDecision = (s, resumedNoPause) -> s == RecreationLogic.Sdl.PAUSED;
        w.hostRuns();
        w.home();
        w.recreate(true, false);
        check("the released host drew before the new surface".equals(kept(w)), "the old onDestroy decision",
                "the model no longer shows M1's bug");

        // 6. A re-creation of a resumed activity whose onPause park times out: onDestroy parks it.
        w = new World();
        w.hostRuns();
        w.recreate(true, false);
        checkKept(w, "resumed, onPause's park timed out");

        // 7. Three back to back, each before the new surface.
        w = new World();
        w.hostRuns();
        for (int i = 0; i < 3; ++i) {
            w.recreate(false, false);
            check(!w.ended, "three back to back", "re-creation " + (i + 1) + " ended the app");
            if (i < 2) {
                w.onCreateKept();
                w.hostRuns();
            }
        }
        checkKept(w, "three back to back");

        if (failures > 0) {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("recreation model test passed");
    }
}
