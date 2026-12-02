// Android's system picker: the Storage Access Framework (DocumentsUI) through SDL's own file
// dialog (makeSdlPicker over SDL_ShowFileDialogWithProperties), with two Android hooks.
#include "file_picker.hpp"

#include <SDL3/SDL.h>
#include <android/looper.h>
#include <jni.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <functional>
#include <memory>
#include <utility>

namespace wb::sdl3::detail {

namespace {

// SDL 3.4.18 answers from SDLActivity.onActivityResult (the activity's UI thread) through
// onNativeFileDialog, and only clears its request (C: the callback; Java: mFileDialogState) after
// that callback returns. A request started before then would be refused, or, worse, have its own
// state cleared and its answer dropped. So the answer waits for the UI thread's looper to come
// round again (an eventfd that is already readable), which is after onActivityResult returned.
int runDeferred(int fd, int /*events*/, void* data) {
  const std::unique_ptr<std::function<void()>> job(static_cast<std::function<void()>*>(data));
  if (ALooper* looper = ALooper_forThread()) ALooper_removeFd(looper, fd);
  close(fd);
  (*job)();
  return 0;
}

void afterSdlCallback(std::function<void()> job) {
  ALooper* looper = ALooper_forThread();
  const int fd = looper ? eventfd(1, EFD_CLOEXEC | EFD_NONBLOCK) : -1;
  if (fd < 0) {
    job();  // not a looper thread (an error SDL reported off the UI thread): nothing to wait for
    return;
  }
  auto* held = new std::function<void()>(std::move(job));
  if (ALooper_addFd(looper, fd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, &runDeferred, held) != 1) {
    close(fd);
    const std::unique_ptr<std::function<void()>> owned(held);
    (*owned)();
  }
}

bool clearedException(JNIEnv* env) {
  if (!env->ExceptionCheck()) return false;
  env->ExceptionClear();
  return true;
}

// SDL's Java starts ACTION_CREATE_DOCUMENT without a title, so DocumentsUI would offer no name.
// WidgetBoxActivity.setNextDocumentTitle hands the name to its startActivityForResult, which SDL
// calls on this thread inside show. An activity that is not a WidgetBoxActivity has no such
// method: the picker then opens without a name.
void setDocumentTitle(const char* title) {
  auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
  if (!env) return;
  auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
  if (!activity) return;
  jclass cls = env->GetObjectClass(activity);
  const jmethodID set = env->GetStaticMethodID(cls, "setNextDocumentTitle", "(Ljava/lang/String;)V");
  if (!clearedException(env) && set) {
    jstring text = title ? env->NewStringUTF(title) : nullptr;
    if (!clearedException(env)) env->CallStaticVoidMethod(cls, set, text);
    clearedException(env);
    if (text) env->DeleteLocalRef(text);
  }
  env->DeleteLocalRef(cls);
  env->DeleteLocalRef(activity);
}

}  // namespace

std::unique_ptr<PickerImpl> makeSystemPicker() {
  SdlPickerHooks hooks;
  hooks.show = &SDL_ShowFileDialogWithProperties;
  hooks.afterCallback = &afterSdlCallback;
  hooks.saveTitle = &setDocumentTitle;
  return makeSdlPicker(std::move(hooks));
}

}  // namespace wb::sdl3::detail
