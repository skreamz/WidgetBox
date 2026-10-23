# The pinned SDL3 release: the one source of its version, URL and hash. Used by WidgetBoxSDL3.cmake
# (FetchContent) and by the Android Gradle build's tarball fetch. Plain variables only, so script
# mode (cmake -P) can include it too.
set(WB_SDL3_VERSION 3.4.18)
set(WB_SDL3_URL
  "https://github.com/libsdl-org/SDL/releases/download/release-${WB_SDL3_VERSION}/SDL3-${WB_SDL3_VERSION}.tar.gz")
set(WB_SDL3_SHA256 9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3)
