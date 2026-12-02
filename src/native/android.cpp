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
//   - onSettings(ptr, fontScale, reducedMotion): the text scale and reduced motion.
//   - requestPark(ptr), awaitPark(ptr) and onActivity(ptr, activity): WidgetBoxActivity is
//     re-created (a configuration change its configChanges does not list) and this main keeps
//     running. From the old activity's onPause (or onDestroy, when it was already paused) to the
//     new one's onCreate the host thread waits in poll() (it parks in sync), outside SDL's event
//     pump (see requestPark). Then poll() returns true, and the
//     host re-attaches with the new activity, which stops the old listeners and starts new ones.
// Haptics go the other way: haptic() calls WidgetBoxNative.haptic(androidHapticConstant(f,
// SDK_INT)) on the host thread, which hops to the UI thread.
// `ptr` is a heap-held shared_ptr to a Block, shared with the Source. detach marks the Block dead
// (callbacks then drop) and calls WidgetBoxNative.stop(); Java hands the pointer back through
// release(ptr) once its listeners are gone. The Java side holds one slot per process (its state
// is static), so a process has one native::Platform, that is one wb::App.
//
// Threads: the Java callbacks run on the UI thread; attach, detach, refresh and sync on the host
// thread. Block::mutex orders them: nothing is posted once detach marked the Block dead.
#include <android/log.h>
#include <jni.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include <widgetbox/context.hpp>

#include "access_snapshot.hpp"
#include "access_source.hpp"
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
  // An activity re-creation (see parkForRecreation): requested by requestPark on the UI thread,
  // parked by sync on the host thread, released by onActivity (or a timeout). Under mutex.
  std::condition_variable parkChanged;
  bool parkRequested = false;
  bool parked = false;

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

void JNICALL onSettings(JNIEnv*, jclass, jlong ptr, jfloat fontScale, jboolean reducedMotion) {
  if (!ptr) return;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  if (!b.alive) return;
  b.shared->postTextScale(std::isfinite(fontScale) && fontScale > 0 ? fontScale : 1.0f);
  b.shared->postReducedMotion(reducedMotion == JNI_TRUE);
}

// How long awaitPark waits for the host to park, and the host stays parked at most. The first is
// below Android's 5 s input-dispatch ANR; a host mid-frame parks at its next poll().
constexpr std::chrono::milliseconds kParkWait{2500};
constexpr std::chrono::seconds kParkMax{10};

// WidgetBoxActivity.onPause or onDestroy of an activity about to be re-created (UI thread). The
// host thread must not be inside SDL's event pump when the new activity's onCreate replaces SDL's
// lifecycle semaphore (nativeSetupJNI creates a new one; a thread waiting on the old one would
// never wake). requestPark asks the host to park at its next poll() (sync); awaitPark wakes it
// and waits until it is parked, false when it did not park in time.
jboolean JNICALL requestPark(JNIEnv*, jclass, jlong ptr) {
  if (!ptr) return JNI_FALSE;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  if (!b.alive) return JNI_FALSE;
  b.parkRequested = true;
  return JNI_TRUE;
}

jboolean JNICALL awaitPark(JNIEnv*, jclass, jlong ptr) {
  if (!ptr) return JNI_FALSE;
  Block& b = **holderOf(ptr);
  std::shared_ptr<Shared> shared;
  {
    std::lock_guard lock(b.mutex);
    if (!b.alive || !b.parkRequested) return JNI_FALSE;
    shared = b.shared;
  }
  shared->wakeHost();
  std::unique_lock lock(b.mutex);
  if (b.parkChanged.wait_for(lock, kParkWait, [&] { return b.parked || !b.alive; }) && b.parked) return JNI_TRUE;
  b.parkRequested = false;  // too late: the host carries on, and the activity re-creation ends the app
  return JNI_FALSE;
}

// WidgetBoxActivity.onCreate of a re-created activity (UI thread), after SDL's (its new lifecycle
// semaphore exists): releases the parked host, and its next poll() returns true, so the host
// re-attaches with the new activity (wb::App reads it back from SDL).
void JNICALL onActivity(JNIEnv*, jclass, jlong ptr, jobject /*activity*/) {
  if (!ptr) return;
  Block& b = **holderOf(ptr);
  std::lock_guard lock(b.mutex);
  // Posted before the release, so the released host's poll() takes it.
  if (b.alive) b.shared->postActivityChanged();
  b.parkRequested = false;
  b.parkChanged.notify_all();
}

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

class AndroidSource final : public Source {
public:
  explicit AndroidSource(std::shared_ptr<Shared> shared) : shared_(std::move(shared)) {}
  ~AndroidSource() override {
    stop();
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
          {"onSettings", "(JFZ)V", reinterpret_cast<void*>(&onSettings)},
          {"requestPark", "(J)Z", reinterpret_cast<void*>(&requestPark)},
          {"awaitPark", "(J)Z", reinterpret_cast<void*>(&awaitPark)},
          {"onActivity", "(JLandroid/app/Activity;)V", reinterpret_cast<void*>(&onActivity)},
          {"release", "(J)V", reinterpret_cast<void*>(&release)},
      };
      if (env->RegisterNatives(cls_, kNatives, 6) != JNI_OK || failed(env)) return;
      registered_ = true;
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

  void detach(WindowId id) override {
    if (block_ && block_->window == id) stop();
  }

  void refresh() override {
    if (block_) callStatic("settingsChanged");
  }

  void sync(Context& ctx) override {
    if (!block_) return;
    parkForRecreation();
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
  // activity's onCreate) releases it, at most kParkMax.
  void parkForRecreation() {
    std::unique_lock lock(block_->mutex);
    if (!block_->parkRequested) return;
    block_->parked = true;
    block_->parkChanged.notify_all();
    if (!block_->parkChanged.wait_for(lock, kParkMax, [&] { return !block_->parkRequested; }))
      __android_log_print(ANDROID_LOG_ERROR, "WidgetBox",
                          "wb::native: no new activity within %d s of a re-creation; the host thread runs on",
                          static_cast<int>(kParkMax.count()));
    block_->parked = false;
    block_->parkRequested = false;
  }

  // Marks the Block dead (no post after this returns) and has Java remove its listeners.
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
  auto out = std::make_shared<AndroidAccessOut>([weak] {
    const std::shared_ptr<Shared> s = weak.lock();
    const std::shared_ptr<AndroidAccessOut> o = s ? s->androidAccess() : nullptr;
    if (o) (void)o->takeEvents();
  });
  shared->setAndroidAccess(out);
  return out;
}

}  // namespace wb::native::detail
