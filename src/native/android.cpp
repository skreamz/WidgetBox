// Android: the keyboard rectangle, the font scale and reduced motion, through the Java class
// org.widgetbox.app.WidgetBoxNative (platform/android). Attaching a window registers the class's
// natives (RegisterNatives, so nothing depends on exported symbol names, which the static library
// would not keep) and calls WidgetBoxNative.start(activity, ptr); the Java listeners then report
// on the UI thread:
//   - onIme(ptr, imeHeightPx, screenBottomPx, viewTopOnScreenPx): the keyboard's height (0 when
//     hidden), the display's bottom edge and the SDL view's top on the screen, in pixels. They
//     become the window's keyboard rectangle in platform logical units (keyboardRectFromScreen,
//     each divided by the window's pixels per logical unit): with adjustResize the system shrinks
//     a window that is not edge to edge above the keyboard, and the rectangle then starts at its
//     bottom edge; an edge-to-edge window (API 35+) gets the strip the keyboard covers;
//   - onSettings(ptr, fontScale, reducedMotion, density): the text scale, reduced motion and the
//     display's density (densityDpi / 160; Platform::displayDensity), at start and on every
//     configuration change.
//   - requestPark(), awaitPark() and onActivity(activity): WidgetBoxActivity is re-created (a
//     configuration change its configChanges does not list) and this main keeps running. From the
//     old activity's onPause (or onDestroy, when it was already paused) to the new one's onCreate
//     the host thread waits in poll() (it parks in sync), outside SDL's event pump (see
//     requestPark). Then poll() returns true, and the host re-attaches with the new activity,
//     which stops the old listeners and starts new ones. The park takes no `ptr`: its state is the
//     process's (AndroidPark, android_park.hpp), registered at the first attach and kept across
//     every re-attach, so a re-creation that comes while a re-attach is still on its way to Java
//     (sPtr dead or 0) parks the host all the same.
// Haptics go the other way: haptic() calls WidgetBoxNative.haptic(androidHapticConstant(f,
// SDK_INT)) on the host thread, which hops to the UI thread. So does the orientation:
// setOrientation() calls WidgetBoxNative.setOrientation(androidOrientation(o)).
// Accessibility (4e): the host thread publishes each window's snapshot at each accessibility flush
// (AndroidAccessOut, access_snapshot.hpp), then makeAndroidAccessOut's notify hook calls
// WidgetBoxNative.a11yEvents(kinds, ids, texts) with the flush's events, which hops to the UI
// thread. There the surface's node provider (WidgetBoxAccessibility) reads the latest snapshot
// through the a11y natives (a11yNode, a11yText, a11yChildren, a11yRange, a11yHit, a11yFocus: copies
// of the pure androidNode, androidChildren, ...), never the Context, and posts what a screen reader
// asks through a11yAction (androidActionRequest, then Shared::postAccessAction, applied at the next
// poll()). onA11yState(ptr, enabled) reports AccessibilityManager.isEnabled() (any enabled service,
// UiAutomation too) as the screen reader state. Java Strings are built with NewString from
// utf16Of (never NewStringUTF, which takes Modified UTF-8) and read with GetStringChars.
// `ptr` (listeners, settings, keyboard, accessibility; never the park) is a heap-held shared_ptr
// to a Block, shared with the Source. detach marks the Block dead
// (callbacks then drop) and calls WidgetBoxNative.stop(); Java hands the pointer back through
// release(ptr) once its listeners are gone. The Java side holds one slot per process (its state
// is static), so a process has one native::Platform, that is one wb::App.
//
// Threads: the Java callbacks run on the UI thread; attach, detach, refresh and sync on the host
// thread. Block::mutex orders them: nothing is posted once detach marked the Block dead. The park
// has its own lock (AndroidPark's), never taken with a Block's.
//
// Re-creations close together (API 37 sends two within 0.1-0.3 s for one change), UI thread U,
// host thread H, SDL's lifecycle queue Q (WidgetBoxActivity explains Q's counting):
//   1. U, old onPause: requestPark, awaitPark; H parks at its next poll(). U, new onCreate: Q gets
//      one counted pause, then onActivity posts the activity change and releases H.
//   2. H: poll() returns true; the App re-attaches (stop: the old Block dead, Java's stop and start
//      queued on U), draws no frame, and at its next pump takes the pause from Q: it now waits in
//      SDL's pause until the new surface's resume.
//   3. U, the next re-creation's onPause, before or after Java's start ran, before or after H took
//      the pause: requestPark finds the process's host (step 1's registration, never undone by
//      the re-attach). When SDL has not resumed the new activity yet (H may be in SDL's pause,
//      where only a resume wakes it: SDL's wake does not end a blocking pause), onPause sends a
//      resume after the request: H wakes (or the pause it has not taken is dropped) and parks at
//      its next poll(), before it draws. awaitPark sees it parked.
//   4. As step 1 from the new onCreate on. A re-creation in the background (no onPause: it ran at
//      HOME) parks from onDestroy, with the resume when SDL is paused, as before.
#include <android/log.h>
#include <jni.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/context.hpp>

#include "access_snapshot.hpp"
#include "access_source.hpp"
#include "android_park.hpp"
#include "native_detail.hpp"

namespace wb::native::detail {
namespace {

// What the Java callbacks and the Source share.
struct Block {
  std::mutex mutex;
  bool alive = true;
  std::shared_ptr<Shared> shared;
  WindowId window{};
  // The last report, pixels (none before the first).
  struct Ime {
    float height, screenBottom, viewTop;
  };
  std::optional<Ime> ime;
  Size logical{};                // the window's size, platform logical units (from sync)
  float pixelsPerLogical = 0;    // its dpiScale(); 0 until sync saw the window

  // Under mutex. The keyboard rectangle the last report gives with the current geometry; nullopt
  // (nothing to post) until both are known or once dead.
  std::optional<std::optional<Rect>> keyboard() const {
    if (!alive || !ime || !(pixelsPerLogical > 0)) return std::nullopt;
    const float k = 1.0f / pixelsPerLogical;
    return keyboardRectFromScreen(logical.w, ime->viewTop * k, ime->screenBottom * k, ime->height * k);
  }
  // Under mutex (so nothing is posted once detach marked the Block dead).
  void postKeyboard() {
    if (const std::optional<std::optional<Rect>> rect = keyboard()) shared->postKeyboardRect(window, *rect);
  }
};

std::shared_ptr<Block>* holderOf(jlong ptr) { return reinterpret_cast<std::shared_ptr<Block>*>(static_cast<std::intptr_t>(ptr)); }

void JNICALL onIme(JNIEnv*, jclass, jlong ptr, jint imeHeightPx, jint screenBottomPx, jint viewTopOnScreenPx) {
  if (!ptr) return;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  if (!b.alive) return;
  b.ime = Block::Ime{static_cast<float>(imeHeightPx > 0 ? imeHeightPx : 0), static_cast<float>(screenBottomPx),
                     static_cast<float>(viewTopOnScreenPx)};
  b.postKeyboard();
}

void JNICALL onSettings(JNIEnv*, jclass, jlong ptr, jfloat fontScale, jboolean reducedMotion, jfloat density) {
  if (!ptr) return;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  if (!b.alive) return;
  b.shared->postTextScale(std::isfinite(fontScale) && fontScale > 0 ? fontScale : 1.0f);
  b.shared->postReducedMotion(reducedMotion == JNI_TRUE);
  b.shared->postDisplayDensity(density);  // drops a value that is not a density
}

// The process's park (one SDL main, one host thread, one Java slot per process). Never destroyed:
// a JNI call may still come in while the process exits.
AndroidPark& processPark() {
  static AndroidPark* park = new AndroidPark();
  return *park;
}

// WidgetBoxActivity.onPause or onDestroy of an activity about to be re-created (UI thread). The
// host thread must not be inside SDL's event pump when the new activity's onCreate replaces SDL's
// lifecycle semaphore (nativeSetupJNI creates a new one; a thread waiting on the old one would
// never wake). requestPark asks the host to park at its next poll() (sync), false when no host is
// attached in the process; awaitPark wakes it and waits until it is parked, false when it did not
// park in time (AndroidPark::kWait).
jboolean JNICALL requestPark(JNIEnv*, jclass) { return processPark().request() ? JNI_TRUE : JNI_FALSE; }

jboolean JNICALL awaitPark(JNIEnv*, jclass) { return processPark().await() ? JNI_TRUE : JNI_FALSE; }

// WidgetBoxActivity.onCreate of a re-created activity (UI thread), after SDL's (its new lifecycle
// semaphore exists): posts the activity change, then releases the parked host, so its poll()
// returns true and the host re-attaches with the new activity (wb::App reads it back from SDL).
void JNICALL onActivity(JNIEnv*, jclass, jobject /*activity*/) { processPark().release(); }

void JNICALL release(JNIEnv*, jclass, jlong ptr) {
  if (ptr) delete holderOf(ptr);
}

// A JNIEnv for the calling thread, attaching it for the scope when the VM does not know it.
class ScopedEnv {
public:
  explicit ScopedEnv(JavaVM* vm) : vm_(vm) {
    if (!vm_) return;
    void* env = nullptr;
    const jint rc = vm_->GetEnv(&env, JNI_VERSION_1_6);
    if (rc == JNI_OK) {
      env_ = static_cast<JNIEnv*>(env);
    } else if (rc == JNI_EDETACHED && vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
      attached_ = true;
    }
  }
  ~ScopedEnv() {
    if (attached_) vm_->DetachCurrentThread();
  }
  ScopedEnv(const ScopedEnv&) = delete;
  ScopedEnv& operator=(const ScopedEnv&) = delete;
  JNIEnv* get() const { return env_; }

private:
  JavaVM* vm_;
  JNIEnv* env_ = nullptr;
  bool attached_ = false;
};

// Clears a pending Java exception; true when there was one.
bool failed(JNIEnv* env) {
  if (!env->ExceptionCheck()) return false;
  env->ExceptionClear();
  return true;
}

// WidgetBoxNative through the activity's class loader (a native thread's FindClass would use the
// system loader, which does not know app classes), as a global reference; null on failure.
jclass loadWidgetBoxNative(JNIEnv* env, jobject activity) {
  jclass activityClass = env->GetObjectClass(activity);
  jmethodID getLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
  env->DeleteLocalRef(activityClass);
  if (failed(env) || !getLoader) return nullptr;
  jobject loader = env->CallObjectMethod(activity, getLoader);
  if (failed(env) || !loader) return nullptr;
  jclass loaderClass = env->GetObjectClass(loader);
  jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
  env->DeleteLocalRef(loaderClass);
  jclass result = nullptr;
  if (!failed(env) && loadClass) {
    jstring name = env->NewStringUTF("org.widgetbox.app.WidgetBoxNative");
    auto local = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, name));
    env->DeleteLocalRef(name);
    if (!failed(env) && local) {
      result = static_cast<jclass>(env->NewGlobalRef(local));
      env->DeleteLocalRef(local);
    }
  }
  env->DeleteLocalRef(loader);
  return result;
}


// ---- Accessibility (4e) ----

static_assert(sizeof(jint) == sizeof(int) && sizeof(jchar) == sizeof(char16_t));

// Calls f(Shared&, const AccessSnapshot&) with the latest published snapshot of the Block's window
// and returns its result; `none` when the Block is dead, the Platform is gone (no AndroidAccessOut)
// or nothing is published yet. Under the Block's lock, so nothing is posted once detach marked it
// dead (the same order as onIme: Block, then Shared; the snapshot's own lock is a leaf).
template <class R, class F>
R withSnapshot(jlong ptr, R none, F&& f) {
  if (!ptr) return none;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  if (!b.alive) return none;
  const std::shared_ptr<AndroidAccessOut> out = b.shared->androidAccess();
  const std::shared_ptr<const AccessSnapshot> snap = out ? out->snapshot(b.window) : nullptr;
  if (!snap) return none;
  return f(*b.shared, *snap);
}

// Null (with no exception pending) when the VM could not make one.
jintArray toJava(JNIEnv* env, const std::vector<int>& v) {
  jintArray a = env->NewIntArray(static_cast<jsize>(v.size()));
  if (failed(env) || !a) return nullptr;
  if (!v.empty()) env->SetIntArrayRegion(a, 0, static_cast<jsize>(v.size()), reinterpret_cast<const jint*>(v.data()));
  if (failed(env)) {
    env->DeleteLocalRef(a);
    return nullptr;
  }
  return a;
}

jstring toJava(JNIEnv* env, std::string_view utf8) {
  const std::u16string u = utf16Of(utf8);
  jstring str = env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
  if (failed(env)) return nullptr;
  return str;
}

std::string fromJava(JNIEnv* env, jstring str) {
  if (!str) return {};
  const jsize len = env->GetStringLength(str);
  const jchar* chars = env->GetStringChars(str, nullptr);
  if (failed(env) || !chars) return {};
  std::string utf8 = utf8Of(std::u16string_view(reinterpret_cast<const char16_t*>(chars), static_cast<std::size_t>(len)));
  env->ReleaseStringChars(str, chars);
  return utf8;
}

// The node's packed fields (androidNode), null when the snapshot has no such virtual view.
jintArray JNICALL a11yNode(JNIEnv* env, jclass, jlong ptr, jint id) {
  return withSnapshot<jintArray>(ptr, nullptr, [env, id](Shared&, const AccessSnapshot& snap) -> jintArray {
    const std::optional<std::vector<int>> packed = androidNode(snap, id);
    return packed ? toJava(env, *packed) : nullptr;
  });
}

// {name, description, value, class name (androidClassName), hint (androidHintText), role description
// (androidRoleDescription)}, null when no such virtual view.
jobjectArray JNICALL a11yText(JNIEnv* env, jclass, jlong ptr, jint id) {
  return withSnapshot<jobjectArray>(ptr, nullptr, [env, id](Shared&, const AccessSnapshot& snap) -> jobjectArray {
    const AccessSnapshotNode* n = snap.find(id);
    if (!n || !androidNode(snap, id)) return nullptr;
    jclass stringClass = env->FindClass("java/lang/String");
    if (failed(env) || !stringClass) return nullptr;
    const std::string hint = androidHintText(n->info, *snap.strings);
    const std::string_view texts[] = {n->info.name, n->info.description, n->info.value, androidClassName(n->info),
                                      hint, androidRoleDescription(n->info, *snap.strings)};
    jobjectArray a = env->NewObjectArray(static_cast<jsize>(std::size(texts)), stringClass, nullptr);
    env->DeleteLocalRef(stringClass);
    if (failed(env) || !a) return nullptr;
    for (std::size_t i = 0; i < std::size(texts); ++i) {
      jstring str = toJava(env, texts[i]);
      if (!str) {
        env->DeleteLocalRef(a);
        return nullptr;
      }
      env->SetObjectArrayElement(a, static_cast<jsize>(i), str);
      env->DeleteLocalRef(str);
      if (failed(env)) {
        env->DeleteLocalRef(a);
        return nullptr;
      }
    }
    return a;
  });
}

// The label of a custom action (androidActionLabel) in the snapshot's language, null for any other.
jstring JNICALL a11yActionLabel(JNIEnv* env, jclass, jlong ptr, jint action) {
  return withSnapshot<jstring>(ptr, nullptr, [env, action](Shared&, const AccessSnapshot& snap) -> jstring {
    const std::string* label = androidActionLabel(action, *snap.strings);
    return label ? toJava(env, *label) : nullptr;
  });
}

// The virtual children (androidChildren; the host's, for -1), null for an unknown id.
jintArray JNICALL a11yChildren(JNIEnv* env, jclass, jlong ptr, jint id) {
  return withSnapshot<jintArray>(ptr, nullptr, [env, id](Shared&, const AccessSnapshot& snap) -> jintArray {
    const std::optional<std::vector<int>> children = androidChildren(snap, id);
    return children ? toJava(env, *children) : nullptr;
  });
}

// {min, max, now, step} (float-safe), null when the node has no range.
jfloatArray JNICALL a11yRange(JNIEnv* env, jclass, jlong ptr, jint id) {
  return withSnapshot<jfloatArray>(ptr, nullptr, [env, id](Shared&, const AccessSnapshot& snap) -> jfloatArray {
    const AccessSnapshotNode* n = snap.find(id);
    if (!n || !n->info.range || !androidNode(snap, id)) return nullptr;
    const AccessRange& r = *n->info.range;
    const jfloat values[] = {static_cast<jfloat>(r.min), static_cast<jfloat>(r.max), static_cast<jfloat>(r.now),
                             static_cast<jfloat>(r.step)};
    jfloatArray a = env->NewFloatArray(4);
    if (failed(env) || !a) return nullptr;
    env->SetFloatArrayRegion(a, 0, 4, values);
    if (failed(env)) {
      env->DeleteLocalRef(a);
      return nullptr;
    }
    return a;
  });
}

// The virtual view under a pixel of the surface (androidHit), -1 (the host) for none.
jint JNICALL a11yHit(JNIEnv*, jclass, jlong ptr, jint x, jint y) {
  return withSnapshot<jint>(ptr, kAndroidHostViewId,
                            [x, y](Shared&, const AccessSnapshot& snap) -> jint { return androidHit(snap, x, y); });
}

// The input focus's virtual id (androidFocus), -1 for none.
jint JNICALL a11yFocus(JNIEnv*, jclass, jlong ptr) {
  return withSnapshot<jint>(ptr, kAndroidHostViewId,
                            [](Shared&, const AccessSnapshot& snap) -> jint { return androidFocus(snap); });
}

// AccessibilityNodeProvider.performAction for a virtual view: true when the snapshot has the node
// and it lists the action (androidActionRequest), which is then posted for the host's next poll().
// The action's own outcome is not known here.
jboolean JNICALL a11yAction(JNIEnv* env, jclass, jlong ptr, jint id, jint action, jstring text, jint a, jint b) {
  const std::string utf8 = fromJava(env, text);
  return withSnapshot<jboolean>(ptr, JNI_FALSE, [&](Shared& shared, const AccessSnapshot& snap) -> jboolean {
    std::optional<AccessRequest> request = androidActionRequest(snap, id, action, a, b, utf8);
    if (!request) return JNI_FALSE;
    shared.postAccessAction(request->node, request->action, std::move(request->args), request->partsChange);
    return JNI_TRUE;
  });
}

// AccessibilityManager.isEnabled() (UI thread, at start and on each state or touch exploration
// change): the screen reader state, applied at the next poll().
void JNICALL onA11yState(JNIEnv*, jclass, jlong ptr, jboolean enabled) {
  if (!ptr) return;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  if (!b.alive) return;
  b.shared->postScreenReader(enabled == JNI_TRUE);
}

// Where the notify hook sends a flush's events: WidgetBoxNative.a11yEvents, and the window the
// Java side shows. Set by the AndroidSource that registered the natives (host thread); one per
// process, as the Java side's state is.
struct JavaLink {
  std::mutex mutex;
  JavaVM* vm = nullptr;
  jclass cls = nullptr;          // the AndroidSource's global reference
  jmethodID events = nullptr;    // WidgetBoxNative.a11yEvents(int[], int[], String[])
  std::optional<WindowId> window;
};
JavaLink& javaLink() {
  static JavaLink link;
  return link;
}

// The notify hook's work (host thread, during the flush, no lock of the AccessOut held): the
// attached window's events to Java, which only posts them to the UI thread (no wait, so no
// deadlock with a re-creation's park).
void sendAccessEvents(std::vector<AndroidAccessEvent> events) {
  JavaVM* vm = nullptr;
  jclass cls = nullptr;
  jmethodID method = nullptr;
  std::optional<WindowId> shown;
  {
    JavaLink& link = javaLink();
    std::lock_guard lock(link.mutex);
    vm = link.vm;
    cls = link.cls;
    method = link.events;
    shown = link.window;
  }
  if (!vm || !cls || !method || !shown) return;
  std::erase_if(events, [w = *shown](const AndroidAccessEvent& e) { return e.window != w; });
  if (events.empty()) return;
  ScopedEnv scoped(vm);
  JNIEnv* env = scoped.get();
  if (!env) return;
  // The host thread stays attached: every local reference goes with the frame.
  if (env->PushLocalFrame(16) != JNI_OK) {
    failed(env);
    return;
  }
  const auto n = static_cast<jsize>(events.size());
  std::vector<jint> kinds(events.size()), ids(events.size());
  for (std::size_t i = 0; i < events.size(); ++i) {
    kinds[i] = static_cast<jint>(events[i].kind);
    ids[i] = events[i].id;
  }
  jintArray javaKinds = env->NewIntArray(n);
  jintArray javaIds = failed(env) ? nullptr : env->NewIntArray(n);
  jclass stringClass = failed(env) ? nullptr : env->FindClass("java/lang/String");
  jobjectArray texts = failed(env) || !stringClass ? nullptr : env->NewObjectArray(n, stringClass, nullptr);
  if (!failed(env) && javaKinds && javaIds && texts) {
    env->SetIntArrayRegion(javaKinds, 0, n, kinds.data());
    env->SetIntArrayRegion(javaIds, 0, n, ids.data());
    bool ok = !failed(env);
    for (std::size_t i = 0; ok && i < events.size(); ++i) {
      if (events[i].kind != AccessEvent::Kind::Announcement || events[i].text.empty()) continue;
      jstring str = toJava(env, events[i].text);
      if (str) {
        env->SetObjectArrayElement(texts, static_cast<jsize>(i), str);
        env->DeleteLocalRef(str);
      }
      ok = !failed(env);
    }
    if (ok) {
      env->CallStaticVoidMethod(cls, method, javaKinds, javaIds, texts);
      failed(env);
    }
  }
  env->PopLocalFrame(nullptr);
}

class AndroidSource final : public Source {
public:
  explicit AndroidSource(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}
  ~AndroidSource() override {
    stop();
    processPark().clearHost(shared_.get());
    if (cls_) {
      JavaLink& link = javaLink();
      std::lock_guard lock(link.mutex);
      if (link.cls == cls_) {
        link.vm = nullptr;
        link.cls = nullptr;
        link.events = nullptr;
        link.window.reset();
      }
    }
    if (cls_) {
      ScopedEnv env(vm_);
      if (env.get()) env.get()->DeleteGlobalRef(cls_);
    }
  }
  AndroidSource(const AndroidSource&) = delete;
  AndroidSource& operator=(const AndroidSource&) = delete;

  void attach(WindowId id, const NativeWindow& nw) override {
    if (nw.kind != HandleKind::Android || !nw.handle || !nw.context) return;
    stop();  // one activity: a second window replaces the first
    if (!vm_) vm_ = static_cast<JavaVM*>(nw.context);
    ScopedEnv scoped(vm_);
    JNIEnv* env = scoped.get();
    if (!env) return;
    const auto activity = static_cast<jobject>(nw.handle);
    if (!cls_ && !(cls_ = loadWidgetBoxNative(env, activity))) return;
    if (!registered_) {
      static const JNINativeMethod kNatives[] = {
          {"onIme", "(JIII)V", reinterpret_cast<void*>(&onIme)},
          {"onSettings", "(JFZF)V", reinterpret_cast<void*>(&onSettings)},
          {"requestPark", "()Z", reinterpret_cast<void*>(&requestPark)},
          {"awaitPark", "()Z", reinterpret_cast<void*>(&awaitPark)},
          {"onActivity", "(Landroid/app/Activity;)V", reinterpret_cast<void*>(&onActivity)},
          {"release", "(J)V", reinterpret_cast<void*>(&release)},
          {"a11yNode", "(JI)[I", reinterpret_cast<void*>(&a11yNode)},
          {"a11yText", "(JI)[Ljava/lang/String;", reinterpret_cast<void*>(&a11yText)},
          {"a11yChildren", "(JI)[I", reinterpret_cast<void*>(&a11yChildren)},
          {"a11yRange", "(JI)[F", reinterpret_cast<void*>(&a11yRange)},
          {"a11yHit", "(JII)I", reinterpret_cast<void*>(&a11yHit)},
          {"a11yFocus", "(J)I", reinterpret_cast<void*>(&a11yFocus)},
          {"a11yAction", "(JIILjava/lang/String;II)Z", reinterpret_cast<void*>(&a11yAction)},
          {"onA11yState", "(JZ)V", reinterpret_cast<void*>(&onA11yState)},
      };
      const jint rc = env->RegisterNatives(cls_, kNatives, static_cast<jint>(std::size(kNatives)));
      // A method the class does not declare leaves a NoSuchMethodError pending: clear it either way.
      if (failed(env) || rc != JNI_OK) {
        __android_log_print(ANDROID_LOG_ERROR, "WidgetBox",
                            "wb::native: WidgetBoxNative lacks a native method, so the Android bridge is off; the "
                            "app's copies of WidgetBox's Java files are probably older than the library");
        return;
      }
      // Newer methods, each optional: an app's older copy of the Java files does not declare them, and
      // must not lose the bridge for it. Without a11yActionLabel the action labels stay English.
      static const JNINativeMethod kOptional[] = {
          {"a11yActionLabel", "(JI)Ljava/lang/String;", reinterpret_cast<void*>(&a11yActionLabel)},
      };
      for (const JNINativeMethod& method : kOptional) {
        env->RegisterNatives(cls_, &method, 1);
        failed(env);
      }
      registered_ = true;
    }
    {
      // The notify hook's way to Java (a missing a11yEvents leaves it null: events are dropped).
      jmethodID events = env->GetStaticMethodID(cls_, "a11yEvents", "([I[I[Ljava/lang/String;)V");
      if (failed(env)) events = nullptr;
      JavaLink& link = javaLink();
      std::lock_guard lock(link.mutex);
      link.vm = vm_;
      link.cls = cls_;
      link.events = events;
      link.window = id;
    }
    jmethodID start = env->GetStaticMethodID(cls_, "start", "(Landroid/app/Activity;J)V");
    if (failed(env) || !start) return;
    auto block = std::make_shared<Block>();
    block->shared = shared_;
    block->window = id;
    // Java's reference; release(ptr) deletes it.
    auto* holder = new std::shared_ptr<Block>(block);
    env->CallStaticVoidMethod(cls_, start, activity, static_cast<jlong>(reinterpret_cast<std::intptr_t>(holder)));
    if (failed(env)) {
      delete holder;
      return;
    }
    block_ = std::move(block);
    // The process's host from the first attach on; a re-attach sets the same Shared again, which
    // keeps a park requested while it ran (between stop() above and Java's start).
    processPark().setHost(shared_);
    if (!sdkInt_) sdkInt_ = readSdkInt(env);
  }

  void haptic(HapticFeedback f) override {
    if (!block_ || !cls_) return;
    ScopedEnv scoped(vm_);
    JNIEnv* env = scoped.get();
    if (!env) return;
    if (!hapticMethod_) {
      hapticMethod_ = env->GetStaticMethodID(cls_, "haptic", "(I)V");
      if (failed(env) || !hapticMethod_) {
        hapticMethod_ = nullptr;
        return;
      }
    }
    env->CallStaticVoidMethod(cls_, hapticMethod_, static_cast<jint>(androidHapticConstant(f, sdkInt_)));
    failed(env);
  }

  bool setOrientation(ScreenOrientation o) override {
    if (!block_ || !cls_) return false;
    ScopedEnv scoped(vm_);
    JNIEnv* env = scoped.get();
    if (!env) return false;
    jmethodID m = env->GetStaticMethodID(cls_, "setOrientation", "(I)V");
    if (failed(env) || !m) return false;
    env->CallStaticVoidMethod(cls_, m, static_cast<jint>(androidOrientation(o)));
    return !failed(env);
  }

  // The window goes (not a re-attach): no host to park any more.
  void detach(WindowId id) override {
    if (block_ && block_->window == id) {
      stop();
      processPark().clearHost(shared_.get());
    }
  }

  void refresh() override {
    if (block_) callStatic("settingsChanged");
  }

  void sync(Context& ctx) override {
    parkForRecreation();  // also between a failed re-attach's stop and the next attach
    if (!block_) return;
    const Window* w = nullptr;
    for (Window* candidate : ctx.windows())
      if (candidate->id() == block_->window) w = candidate;
    if (!w) return;
    const Size size = w->size();
    const float dpi = w->dpiScale();
    if (size.w == known_.w && size.h == known_.h && dpi == knownDpi_) return;
    known_ = size;
    knownDpi_ = dpi;
    // The last report over the new geometry (a rotation), posted (and so woken) after the lock is
    // released. Host thread, as detach: the Block cannot die in between.
    std::optional<std::optional<Rect>> rect;
    {
      std::lock_guard lock(block_->mutex);
      block_->logical = size;
      block_->pixelsPerLogical = dpi;
      rect = block_->keyboard();
    }
    if (rect) shared_->postKeyboardRect(block_->window, *rect);
  }

private:
  // Host thread, in poll(): when requestPark asked, waits here until onActivity (the new
  // activity's onCreate) releases it, at most AndroidPark::kMax after the last request.
  void parkForRecreation() {
    if (processPark().parkIfRequested(shared_.get()) == AndroidPark::Outcome::TimedOut)
      __android_log_print(ANDROID_LOG_ERROR, "WidgetBox",
                          "wb::native: no new activity within %d s of a re-creation; the host thread runs on",
                          static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(AndroidPark::kMax).count()));
  }

  // Marks the Block dead (no post after this returns) and has Java remove its listeners. The park
  // is not the Block's: a re-attach (attach's stop) leaves the process's host registered.
  void stop() {
    if (!block_) return;
    {
      std::lock_guard lock(block_->mutex);
      block_->alive = false;
    }
    block_.reset();
    known_ = {};
    knownDpi_ = 0;
    callStatic("stop");
  }

  // android.os.Build.VERSION.SDK_INT; 0 when it cannot be read.
  static int readSdkInt(JNIEnv* env) {
    jclass version = env->FindClass("android/os/Build$VERSION");
    if (failed(env) || !version) return 0;
    jfieldID field = env->GetStaticFieldID(version, "SDK_INT", "I");
    int sdk = 0;
    if (!failed(env) && field) {
      sdk = env->GetStaticIntField(version, field);
      if (failed(env)) sdk = 0;
    }
    env->DeleteLocalRef(version);
    return sdk;
  }

  void callStatic(const char* name) {
    if (!cls_) return;
    ScopedEnv scoped(vm_);
    JNIEnv* env = scoped.get();
    if (!env) return;
    jmethodID m = env->GetStaticMethodID(cls_, name, "()V");
    if (failed(env) || !m) return;
    env->CallStaticVoidMethod(cls_, m);
    failed(env);
  }

  std::shared_ptr<Shared> shared_;
  JavaVM* vm_ = nullptr;
  jclass cls_ = nullptr;  // global reference
  bool registered_ = false;
  std::shared_ptr<Block> block_;  // the attached window's, null when none
  Size known_{};                  // the geometry sync last gave the Block
  float knownDpi_ = 0;
  int sdkInt_ = 0;                   // the device's API level, read at the first attach
  jmethodID hapticMethod_ = nullptr; // WidgetBoxNative.haptic(int), looked up at the first use
};

}  // namespace

std::unique_ptr<Source> makeSettingsSource(std::shared_ptr<Shared> shared) {
  return std::make_unique<AndroidSource>(std::move(shared));
}

std::shared_ptr<AccessOut> makeAndroidAccessOut(std::shared_ptr<Shared> shared) {
  // The hook finds the out through the Shared it is registered with (weakly: the Shared holds the
  // out, which holds the hook). Host thread, no lock held.
  std::weak_ptr<Shared> weak = shared;
  auto out = makeAndroidSnapshotOut([weak] {
    const std::shared_ptr<Shared> s = weak.lock();
    const std::shared_ptr<AndroidAccessOut> o = s ? s->androidAccess() : nullptr;
    if (o) sendAccessEvents(o->takeEvents());
  });
  shared->setAndroidAccess(out);
  return out;
}

}  // namespace wb::native::detail
