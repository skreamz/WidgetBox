# The pinned SDL3 release: the one source of its version, URL and hash. Used by WidgetBoxSDL3.cmake
# (FetchContent) and by the Android Gradle build's tarball fetch. Plain variables only, so script
# mode (cmake -P) can include it too.
set(WB_SDL3_VERSION 3.4.22)
set(WB_SDL3_URL
  "https://github.com/libsdl-org/SDL/releases/download/release-${WB_SDL3_VERSION}/SDL3-${WB_SDL3_VERSION}.tar.gz")
set(WB_SDL3_SHA256 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
