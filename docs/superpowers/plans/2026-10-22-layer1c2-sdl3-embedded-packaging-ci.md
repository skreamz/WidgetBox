# WidgetBox Layer 1c-2: Embedded Mode, External Textures, Packaging and CI Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Finish Layer 1's SDL3 backend. Embedded hosts get a safe frame order, external GPU textures, an example and a guide. `wb::App` redraws during live resize. WidgetBox installs as a `find_package` config package. CI runs for the first time, on GCC, Clang, MSVC, Apple Clang and MinGW, plus lavapipe and TSan jobs.

**Architecture:**
- **Core changes.**
  - `Context::prepareFrame()` paints every window before the host acquires its command buffer, and the next `render()` reuses that paint, so `render()` creates no texture. This closes the borrowing-mode Vulkan hazard.
  - `post()` calls the wake hook after it releases the post lock. That lets an SDL event watch on the UI thread run `update` and `render` during a live resize.
  - `Context::createExternalTexture` registers a texture that has no pixels.
- **In `widgetbox_sdl3`.**
  - `Renderer` binds host `SDL_GPUTexture`s to those ids.
  - A borrowing frame warns if a texture is created inside it.
  - `wb::App` installs a live-resize event watch.
- **Packaging and CI.**
  - Every library is STATIC. `install(EXPORT)` produces `WidgetBoxConfig.cmake` with components core, text and sdl3. The fetched FreeType and HarfBuzz are exported as internal targets.
  - One CMake script, `tools/ci/run.cmake`, holds each CI job's configure, build and test commands. The workflow and local verification both run it.

**Tech Stack:** C++26 mode (common subset), CMake ≥ 3.30 (developed on 4.4), SDL 3.4.18 (zlib; `find_package(SDL3 3.2)` accepted), SDL_GPU, doctest 2.4.12, Ninja. Developer toolchain: GCC 16.2, Clang 23. CI: GitHub Actions (pins below).

**Spec:** `docs/superpowers/specs/2026-10-21-widgetbox-design.md`. The relevant sections are §5 (find_package, compilers), §6.2 (borrowing mode, render-to-texture), §6.3 (embedded mode, multi-window), §7 Layer 1 (embedded example) and §8 (CI on MSVC, GCC, Clang and Apple Clang). This is **Layer 1c-2**. Scope inputs:
- the "Layer 1c-2 (next plan) will contain" section of `docs/superpowers/plans/2026-10-22-layer1c-sdl3.md`
- every "→ 1c-2" item and the small items in `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

## Global Constraints

- C++26 mode (`cxx_std_26`), restricted to features that GCC, Clang, MSVC, Apple Clang and Android NDK Clang all support. Use no static reflection, contracts, `std::execution`, `std::move_only_function` or `#embed`. Use no `std::jthread`/`std::stop_token` (libc++ in Apple Clang 17).
- MIT license. Every dependency must be MIT-compatible and allow commercial, closed-source use.
- `widgetbox::core` stays free of SDL, GPU and OS code. `widgetbox/app.hpp` includes no SDL header.
- **Static only.** Every WidgetBox library is `add_library(... STATIC ...)`. When `BUILD_SHARED_LIBS` is ON, print one STATUS line: `WidgetBox: BUILD_SHARED_LIBS is ON, but WidgetBox libraries are always static (DLL exports are not supported yet)`. DLL export macros are deferred.
- Public headers are pure ASCII. The existing configure check covers `include/`.
- Warnings-clean on all WidgetBox targets: `-Wall -Wextra -Wpedantic -Werror` / `/W4 /WX /permissive- /utf-8`. Task 1 adds Clang-only proxies for MSVC's conversion warnings.
- The UI is single-threaded. Only `Context::post` and the wake hook it calls run on other threads. SDL event watches can run on any thread that pushes an event.
- Tests:
  - SDL tests use the `offscreen` video driver.
  - GPU tests live in `widgetbox_sdl3_gpu_tests` and run with `LABELS gpu`, `RESOURCE_LOCK gpu` and `SKIP_RETURN_CODE 77`. They exit 77 only when no SDL_GPU backend exists, and fail instead when `WB_REQUIRE_GPU=1`. Every GPU test ends with no GPU warning and a clean Vulkan validation log, unless it says otherwise.
  - Offscreen windows cannot be claimed for a swapchain, so owning-mode presentation is covered by examples and manual runs.
  - Doctest names get the prefixes `sdl3: `, `gpu: ` and `text: `. Never put `;` in a `TEST_CASE` name.
- Consumer tests (configure or install a separate project) carry `LABELS consumer`.
- **Nothing is pushed by this plan.** The implementer cannot see CI results. Pushing needs the user's approval and is the user's call. CI checks that need Windows or macOS are marked "verified on first push".

## Review Focus

1. **A borrowing host that keeps the 1c-1 order** (`beginFrame` → `Context::render()` with no `prepareFrame`) and whose frame needs a new atlas page. It must still draw correctly, and it must warn once that it should call `prepareFrame()`. Test: Task 3, "the old order without prepareFrame warns once".
2. **Worker threads calling `post()` while the user drags a window edge on Windows or macOS.** Live-resize frames run inside SDL's event-watch lock, and the loop must not deadlock. Test: Task 5, "posts from worker threads during live-resize frames never deadlock".
3. **A host that releases its external `SDL_GPUTexture` or unbinds it.** Frames that are still recording must skip that texture, and the renderer must never release a host texture. Test: Task 4, "an unbound or destroyed external texture is skipped and never released by the renderer".
4. **A window created, destroyed or resized between `prepareFrame()` and `render()`.** `render()` must repaint and never use a stale or dangling draw list. Test: Task 2, "update and window changes discard a prepared frame" (run under ASan too).
5. **An installed WidgetBox on a machine that also has a system FreeType and SDL3.** The consumer links the prefix's private FreeType (`lib/widgetbox/`) with no name clash. A fetched SDL3 resolves from the prefix. Test: Task 8, the `widgetbox_consumer_find_package` checks.

---

## Pinned external inputs (all verified on 2026-10-22 during planning)

| What | Pin |
|---|---|
| `llvm.sh` (Clang 23 on Ubuntu) | `https://raw.githubusercontent.com/opencollab/llvm-jenkins.debian.net/076c86e05ebae0ab66edeecd2f0f438ae15de0bb/llvm.sh`, SHA256 `da89c676166fd38eebc669b6355c7da27eb3971437059580e86161256d603dc5`. apt.llvm.org has `clang-23` (23.1.5) for `resolute`. |
| GCC 16.2 container | `gcc:16.2@sha256:3f73339bf0d3d64081cac3f6d9fdafc6dd4cef2b9c49e0a09f91e97cb0eb139a` (Docker Hub official image, linux/amd64, pushed 2026-10-07) |
| `actions/checkout` | v7.0.1 = `3d3c42e5aac5ba805825da76410c181273ba90b1` |
| `actions/cache` | v6.1.0 = `55cc8345863c7cc4c66a329aec7e433d2d1c52a9` |
| `msys2/setup-msys2` | v2.33.0 = `ec48f7c5447b3140e2b088413ae3a55687bccb6e` |
| actionlint (local lint only) | `https://github.com/rhysd/actionlint/releases/download/v1.7.12/actionlint_1.7.12_linux_amd64.tar.gz`, SHA256 `8aca8db96f1b94770f1b0d72b6dddcb1ebb8123cb3712530b08cc387b349a3d8` |
| Runners | `ubuntu-26.04` (GCC 15.2 and Clang 20.1.8 preinstalled, CMake 4.4.4, Ninja 1.13.2); `windows-2025-vs2026` (VS 2026 18.10, CMake 4.4.4, Ninja); `macos-26` (arm64, Xcode 26.6 default, CMake 4.4.4, Ninja) |

**What was verified on this machine (Arch; GCC 16.2.1, Clang 23.1.3, CMake 4.4.4; system SDL 3.4.18; no lavapipe, docker, actionlint or MSVC headers):**
- **Ubuntu 26.04 archive.**
  - Its `g++-16` is the pre-release `16-20260322`, and `ppa:ubuntu-toolchain-r/test` has no gcc-16 for resolute. Hence the GCC 16.2 container.
  - It has `mesa-vulkan-drivers` 26.0.3, `vulkan-validationlayers` 1.4.341.0, `libsdl3-dev` 3.4.2, `libfreetype-dev` 2.14.2 and `libharfbuzz-dev` 12.3.2.
- **Packaging spike 1.** A static library that links the fetched FreeType 2.14.3 `freetype` target PRIVATE installs and exports with `install(TARGETS freetype EXPORT ... ARCHIVE DESTINATION lib/p)`. The export works with `EXPORT_NAME` changed and without touching its include dirs: FreeType's interface include is `$<INSTALL_INTERFACE:include/freetype2>` plus BUILD_INTERFACE paths. A separate `find_package` consumer links and runs.
- **Packaging spike 2.** A fetched SDL 3.4.18 with `SDL_INSTALL ON` installs `lib/cmake/SDL3/SDL3Config.cmake` **only when it is not `EXCLUDE_FROM_ALL`**: with `EXCLUDE_FROM_ALL` nothing of SDL was installed. Then an exported target that links `SDL3::SDL3` references `SDL3::SDL3-static`, and a consumer whose config calls `find_dependency(SDL3 3.2 CONFIG)` with `CMAKE_PREFIX_PATH=<prefix>` resolves `SDL3_DIR` to the prefix's copy, ahead of `/usr/lib/cmake/SDL3`.
- **SDL event watches.** `SDL_DispatchEventWatchList` (SDL 3.4.18, `src/events/SDL_eventwatch.c`) holds the watch list's mutex while it calls every watch. `SDL_PushEvent` calls the watches on the pushing thread. `SDL_EVENT_WINDOW_EXPOSED` has `data1 == 1` for live-resize exposes.
- **SDL Vulkan.** `VULKAN_CreateTexture` acquires and submits an internal barrier command buffer, and `VULKAN_Submit` runs `VULKAN_INTERNAL_DefragmentMemory` when allocations are queued for defragmentation. `VULKAN_CreateBuffer`, `VULKAN_CreateTransferBuffer` and pipeline creation never submit.
- **MSVC proxy.** Building every target with Clang plus `-Wshorten-64-to-32 -Wimplicit-int-conversion -Wimplicit-float-conversion -Wsign-compare -Wshadow` reports exactly 3 sites, all `-Wimplicit-int-float-conversion`: `src/text/glyph_cache.cpp:61` and `tests/sdl3/test_platform.cpp:152-153`.
- **clang-cl.** `/usr/bin/clang-cl` (23.1.3) exists but has no MSVC STL or Windows SDK (`'vector' file not found`), so no local MSVC compile is possible without the user accepting the MSVC license for an `xwin` splat. This plan does not do that.

## Decisions

- **The borrowing hazard is fixed by `Context::prepareFrame()`, not by moving texture creation into `record()`.**
  - `GpuCore::record()` runs inside `Renderer::render()` on the host's command buffer, which the host has already acquired and may already have recorded its scene into. Creating a texture there would still submit SDL's internal barrier buffer, and could still defragment textures that `cmd` references. So deferring into `record()` does not close the hazard. The only safe moment is before the host acquires `cmd`.
  - The equivalent fix: `prepareFrame()` paints every window. That runs `fonts().beginFrame()` (atlas eviction) and every glyph upload, and creates every texture. Then `render()`, with a prepared frame, paints nothing and so calls no `createTexture`.
  - Borrowing call order: `update` → `prepareFrame` → acquire `cmd` → host passes → `beginFrame(cmd)` → `setTarget` → `Context::render()` → submit.
  - Owning mode and `wb::App` are unchanged: they acquire inside `render()`, after painting.
- **The old order still works but warns.** A `Renderer::createTexture` in borrowing mode between `beginFrame` and the end of `render()` still creates the texture (so the frame draws correctly). It logs `SDL_LogWarn(SDL_LOG_CATEGORY_GPU, ...)` once per renderer, naming `Context::prepareFrame()`. `Renderer::gpuTexturesCreated()` counts `SDL_CreateGPUTexture` calls for tests.
- **A prepared frame is consumed by the next `render()`.** It is discarded by `update()`, `createWindow`, `destroyWindow` (when it actually destroys), `setUserScale`, `suspend` and `deviceLost`. In those cases `render()` paints itself, as in 1c-1. Without a prepared frame, `render()` behaves exactly as before.
- **The wake hook runs after `post()` releases the post lock.**
  - `post()` copies a `std::shared_ptr<const std::function<void()>>` under the lock and calls it after unlocking. `setWakeHook` swaps that pointer under the lock.
  - The hook may now call `post()`. It still must be cheap and thread-safe, and must call no other Context method (it runs on the posting thread). An exception from the hook still propagates, and the job stays queued.
- **Live resize: why the watch cannot deadlock.**
  - The deadlock 1c-1 avoided is a lock-order inversion, not just same-thread recursion:
    - A UI-thread watch holds SDL's watch-list mutex, calls `update()`, and needs Context's post mutex.
    - A worker in `post()` would hold the post mutex while its wake hook's `SDL_PushEvent` waits for the watch-list mutex.
  - Gating the watch on the event type alone does not prevent this, because the *worker* never reaches our watch: it blocks on SDL's mutex before any watch runs.
  - With the hook outside the post lock, no thread ever holds the post mutex while it waits for an SDL lock. Only the watch side nests them (SDL mutex, then post mutex), so there is one lock order and no cycle.
  - `wb::App`'s watch acts only when all four of these hold; otherwise it returns at once and touches nothing:
    1. `type == SDL_EVENT_WINDOW_EXPOSED && window.data1 == 1` (live resize, never the wake event).
    2. `SDL_GetCurrentThreadID() == ownerThread` (the App's constructing thread). This is checked first, so other threads never read App state.
    3. `!busy`: the App is not inside its own `processEvent`, `update`, `render` or show step. `busy` is false only inside `SDL_WaitEventTimeout` / `SDL_PollEvent` and outside `iterate`, so a synchronous expose raised by a widget callback is never handled re-entrantly.
    4. `!inWatch`.
  - When it acts, it runs: `syncWindows`, `requestRedraw`, `update(realDt)`, `syncWindows`, `render`, `++frames`.
- **External textures.**
  - The Context side is a registry entry with `external = true` and no pixels. The renderer side is `GpuCore::externals_` (id → host `SDL_GPUTexture*`, never released). An external id is sampled in `TextureRGBA` mode, so its contents must be **premultiplied**, sRGB-encoded and in a non-sRGB format, the same as the renderer's own RGBA8 textures after upload.
  - The host must create the texture on `renderer.device()`, with `SDL_GPU_TEXTUREUSAGE_SAMPLER`, as a 2D texture. If the host renders into it in the same command buffer, it must do so before `Context::render()`; SDL_GPU orders passes within one command buffer.
  - **Host destruction rule:** before `SDL_ReleaseGPUTexture`, the host calls `ctx.destroyTexture(id)` (or `renderer.setExternalTexture(id, nullptr)` to keep the id). Frames already submitted are safe, because SDL defers the release until they finish. Releasing a texture that is still bound and then rendering is undefined: the renderer holds a raw pointer it cannot validate. An unbound id is skipped like any unknown texture. `deviceLost`/`resume` never touch externals; after a real device loss the host re-binds.
- **Packaging: fetched FreeType and HarfBuzz are installed and exported as internals** (decided, verified by spike 1; no `WIDGETBOX_USE_SYSTEM_DEPS` requirement).
  - Rationale: spec goal 4 and §5 want the default configuration to install and `find_package` cleanly. Requiring system deps would make `cmake --install` of the default build fail for text.
  - Names and paths:
    - The export namespace is `widgetbox::`, the same as the in-tree aliases, so consumer code is identical under `add_subdirectory` and `find_package`. The targets are `widgetbox::core`, `widgetbox::text` and `widgetbox::sdl3`, plus the internals `widgetbox::wb_freetype` and `widgetbox::wb_harfbuzz`.
    - Internal archives go to `${CMAKE_INSTALL_LIBDIR}/widgetbox/` so they never overwrite a system `libfreetype.a`.
  - Fetched SDL3 is installed by SDL's own rules (`SDL_INSTALL ON`, not `EXCLUDE_FROM_ALL`, per spike 2), and the config calls `find_dependency(SDL3 3.2 CONFIG)`.
  - A system FreeType or HarfBuzz (`WIDGETBOX_USE_SYSTEM_DEPS`) is re-found by the config.
  - A non-imported target the consumer supplied (the `add_subdirectory` case) cannot be exported. That component is then not installed, with a STATUS line. sdl3 is skipped too if text is built but not installed, because `widgetbox::sdl3` links it publicly.
- **MSVC and Apple Clang without the machines.**
  - Clang gets permanent proxy flags for MSVC's /W4 conversion and shadow warnings (measured: 3 sites). A review checklist in Task 1 covers what no proxy catches.
  - `std::jthread` goes. MinGW gets `-Wa,-mbig-obj` on every WidgetBox target.
  - Everything else is "verified on first push".
- **CI layout.**
  - One driver, `tools/ci/run.cmake`, has a job table, so every job's exact commands run locally too.
  - Linux runs GCC 16.2 (container), Clang 23 (pinned `llvm.sh`, plus the shader check), lavapipe (Clang 23, system deps, `-L gpu`) and TSan (Clang 23).
  - It also runs the README's minimum compilers, GCC 15 and Clang 20 (preinstalled on `ubuntu-26.04`), so the README minimums are tested.
  - The other jobs are MSVC (VS 2026), MinGW (MSYS2 UCRT64) and macOS (Apple Clang, plus `metal -c` over the committed `.msl`).
- **The embedded example's smoke test uses a real GPU device.**
  - Under `offscreen`, claiming fails. In smoke mode the host then draws each window into its own offscreen texture instead of a swapchain. The borrowing path, external texture and tear-off are still exercised, and real work is submitted.
  - It exits 77 when no SDL_GPU device exists. It is labelled `gpu`, so it runs in the lavapipe job.
- **Small follow-ups folded in**, where this plan already edits the file:
  - `~DispatchGuard` stops terminating: `flushDeferred` catches a throwing deferred `destroyWindowNow`, finishes the flush, and stores the first exception. The public entry points rethrow it after their outermost guard (Task 2).
  - `update()` during `~Context` is a no-op (Task 2).
  - The `onWindowDestroying` doc gains the `SDL_EVENT_WINDOW_DESTROYED` exception (Task 5).
  - The test_platform OVERRIDE-hint scope guard (Task 1).

---

## File Structure

```
CMakeLists.txt                       STATIC core, BUILD_SHARED_LIBS status, GNUInstallDirs, WIDGETBOX_INSTALL,
                                     INSTALL_INTERFACE include dir, EXPORT_NAMEs, include(WidgetBoxInstall)
cmake/WidgetBoxWarnings.cmake        Clang MSVC-proxy flags, MinGW -Wa,-mbig-obj
cmake/WidgetBoxTextDeps.cmake        install-time: no EXCLUDE_FROM_ALL, EXPORT_NAME wb_freetype/wb_harfbuzz,
                                     BUILD_INTERFACE on wb_harfbuzz's include dir
cmake/WidgetBoxSDL3.cmake            install-time: SDL_INSTALL ON, no EXCLUDE_FROM_ALL
cmake/WidgetBoxInstall.cmake         (new) install rules, export, config and version files, component gating
cmake/WidgetBoxConfig.cmake.in       (new) components, find_dependency
include/widgetbox/context.hpp        prepareFrame, framePrepared, createExternalTexture, wake-hook and guard docs
include/widgetbox/sdl3.hpp           setExternalTexture, registerExternal, hasExternalTexture, gpuTexturesCreated,
                                     rewritten "Known hazard", watch rule, onWindowDestroying note
include/widgetbox/app.hpp            live-resize docs
src/core/context.cpp, backend.cpp, render.cpp
src/sdl3/gpu_core.hpp/.cpp, renderer.cpp, platform.cpp (comment), app.cpp, app_detail.hpp
src/text/glyph_cache.cpp             one explicit cast
tests/CMakeLists.txt                 consumer labels, install consumer, TOOLS_DIR in the binary dir, sdl3 TIMEOUT
tests/core/                          test_backend.cpp, test_post.cpp (std::thread), test_external.cpp (new)
tests/sdl3/                          test_app.cpp, test_platform.cpp
tests/sdl3/gpu/                      test_gpu_frame.cpp (new), test_gpu_external.cpp (new)
tests/text/test_atlas.cpp
tests/consumer_sdl3/                 BUILD_SHARED_LIBS mode
tests/consumer_install/              (new) CMakeLists.txt, main.cpp, check.cmake
examples/CMakeLists.txt, examples/embedded/main.cpp (new)
docs/guides/embedding-sdl3.md        (new)
tools/ci/run.cmake                   (new) CI job driver
.github/workflows/ci.yml             rewritten
README.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Static-only libraries and portability for MSVC, Apple Clang and MinGW

**Files:**
- Modify: `CMakeLists.txt`, `cmake/WidgetBoxWarnings.cmake`, `src/text/glyph_cache.cpp:61`, `tests/sdl3/test_platform.cpp` (lines 152-153 and the createWindow-failure test at 238), `tests/core/test_post.cpp`, `tests/consumer_sdl3/CMakeLists.txt`, `tests/consumer_sdl3/check.cmake`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces:
  - `widgetbox_core` is `STATIC`, like text and sdl3 already are.
  - `wb_set_warnings(target)` also adds these flags for `CMAKE_CXX_COMPILER_ID MATCHES "Clang"` with a non-MSVC frontend: `-Wshorten-64-to-32 -Wimplicit-int-conversion -Wimplicit-float-conversion -Wimplicit-int-float-conversion -Wsign-compare -Wshadow`. Add a comment: "proxies for MSVC /W4 C4244, C4267, C4305, C4389 and C4456-C4457". On MinGW with GNU, it adds `-Wa,-mbig-obj` (every target, including tests and examples).
  - The ctest `widgetbox_consumer_shared_libs_stay_static` (LABELS consumer).

- [ ] **Step 1: Write the failing consumer test.**
  - Pass `check.cmake` a new `-DSHARED=ON`, which adds `-DBUILD_SHARED_LIBS=ON` and `-DWB_CONSUMER_EXPECT_STATIC=ON`. The script captures the configure output and fails unless it contains `WidgetBox libraries are always static`.
  - In `tests/consumer_sdl3/CMakeLists.txt`, under `WB_CONSUMER_EXPECT_STATIC`: `get_target_property(_t widgetbox_core TYPE)`, and the same for `widgetbox_sdl3`; `FATAL_ERROR` unless both are `STATIC_LIBRARY`.
  - In `tests/CMakeLists.txt`, add `LABELS consumer` to every `widgetbox_consumer_*` test.
- [ ] **Step 2: Run it to verify it fails.** `ctest --test-dir build -R shared_libs_stay_static` fails: `widgetbox_core` is `SHARED_LIBRARY` and no status line is printed.
- [ ] **Step 3: Implement the static policy and the warnings.**
  - `add_library(widgetbox_core STATIC ...)`. Add `if(BUILD_SHARED_LIBS) message(STATUS "<exact line from Global Constraints>") endif()` right after `project()`.
  - Extend `wb_set_warnings` as specified. Fix the 3 measured sites with explicit `static_cast<float>(...)`.
  - Replace `std::jthread` in `test_post.cpp` with `std::thread` plus an explicit `join()` loop.
  - Wrap the `SDL_HINT_OVERRIDE` hint in `test_platform.cpp`'s createWindow-failure test in a scope guard (a local struct whose destructor calls `SDL_ResetHint(SDL_HINT_VIDEO_DRIVER)` and then `SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen")`).
- [ ] **Step 4: Run the MSVC and Apple Clang review checklist.** Grep each item and fix any hit. Record "checked, N hits fixed" per item in the task report.
  1. C4458/C4457: a parameter or local that hides a member, in member functions (Clang has no equivalent outside constructors): `grep -nE "\b(size|width|height|id|desc|window|ctx|scale|title)\b" src/**/*.cpp`, then review member functions of classes with the same-named member.
  2. C4146: unary minus on an unsigned operand.
  3. C4127: a constant `if` condition that is not `if constexpr`.
  4. C4702: code after a call to a `[[noreturn]]` function.
  5. C4996: `getenv`, `strcpy`, `sprintf`, `fopen` and `localtime` (expected 0; tests use `SDL_getenv`).
  6. `__attribute__`, `__builtin_` and `#warning` outside `#if defined(__GNUC__)` (expected 0).
  7. `M_PI` without `<numbers>` (expected 0).
  8. Designated initializers out of declaration order (Clang already errors).
  9. Apple Clang 17 / libc++: `std::jthread`, `std::stop_token`, `std::format`, `std::print`, `std::expected`, `std::flat_map`, `std::generator`, `std::ranges::to`, `std::views::enumerate` and floating-point `std::to_chars`/`std::from_chars` (expected 0 after Step 3).
- [ ] **Step 5: Run the tests to verify they pass, on both compilers.** Run `cmake --build build && ctest --test-dir build --output-on-failure`, then `cmake --build build-clang && ctest --test-dir build-clang --output-on-failure`. Both pass with no warnings, and `ctest -R shared_libs_stay_static` passes.
- [ ] **Step 6: Commit.** `build: static-only libraries, MSVC-proxy warnings on Clang, MinGW big-obj, portable tests`

---

### Task 2: Core: prepared frames, wake hook outside the post lock, deferred-flush exceptions

**Files:**
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp` (`post`, `update`, `setUserScale`, window create/destroy, `flushDeferred`, `~Context`), `src/core/backend.cpp` (`render`, new `prepareFrame`, `suspend`, `deviceLost`; `paintWindow` stays in `render.cpp`, unchanged), `include/widgetbox/sdl3.hpp` (one sentence of the Platform doc), `src/sdl3/platform.cpp` (the `lifecycleWatch` comment)
- Test: `tests/core/test_backend.cpp`, `tests/core/test_post.cpp`

**Interfaces:**
- Produces (on `wb::Context`):
  - `void prepareFrame()`:
    - While suspended or device-lost it does nothing.
    - Otherwise it calls `fonts().beginFrame()` once, then `paintWindow` for every window in `windows()` order, and stores one `FrameOutput` per window (`pixelSize` and `scale` as in `render()`).
    - It runs inside a `DispatchGuard` and does not clear `needsRedraw`.
    - Doc: "Borrowing hosts call it before acquiring their command buffer: every texture painting needs (new atlas pages included) is created here, and the next render() paints nothing."
  - `bool framePrepared() const`.
  - `render()`: with a prepared frame, it skips `beginFrame` and painting and renders the stored outputs. The rest is unchanged: it clears `needsRedraw`, makes one `renderer->render`, and runs inside a `DispatchGuard`.
  - These discard a prepared frame: `update()`, `createWindow`, `destroyWindowNow`, `setUserScale` (when the scale changes), `suspend()` and `deviceLost()`. So does `render()` itself.
  - `post()` calls the wake hook after releasing `postMutex_`. Rewrite the `setWakeHook` doc to say this: "runs on the posting thread with no Context lock held; may call post(); must be cheap and thread-safe and call no other Context method".
  - `flushDeferred` catches an exception from `destroyWindowNow` and keeps flushing. It stores the first exception in a private `std::exception_ptr deferredError_`. `update()`, `render()`, `prepareFrame()` and `destroyWindow()` call a private `rethrowDeferred()` after their outermost guard has closed. `~Context` drops the error.
  - A private `bool tearingDown_` is set at the top of `~Context`. `update()` returns at once while it is set.
- `sdl3.hpp` Platform doc: "SDL event watches and filters may run on any thread that pushes an event. Call Context from one only on the UI thread and never re-entrantly (see wb::App's live-resize watch)." Replace the "under Context's post lock" sentence.

- [ ] **Step 1: Write the failing tests.**

```cpp
// test_backend.cpp. PaintCounter: Widget whose paintContent increments *n.
// MakesTexture: on its first paintContent it calls context()->createTexture({1,1,RGBA8}, red), stores
// the id, then always p.image(id, bounds, {0,0,1,1}).
TEST_CASE("prepareFrame paints every window once and render reuses it without painting") {
    // two windows, a PaintCounter in each; RecordingRenderer r
    // prepareFrame(): n == 2, r.renderCalls.empty(), framePrepared()
    // render(): n == 2, r.renderCalls.size() == 1, renderCalls[0].size() == 2, !framePrepared(), !needsRedraw()
}
TEST_CASE("textures created while painting are created in prepareFrame, never in render") {
    // base = r.createCalls; prepareFrame() → r.createCalls == base + 1; render() → still base + 1,
    // and renderCalls[0][0].drawList names the new id
}
TEST_CASE("font beginFrame runs in prepareFrame and not again in render") { /* counting provider: 1 call */ }
TEST_CASE("update and window changes discard a prepared frame") {
    // prepareFrame; update(0); render → n increments again
    // prepareFrame; destroyWindow(second); render → paints the remaining window, renderCalls.back().size() == 1
    // prepareFrame; createWindow({}); render → renderCalls.back().size() == 2
}
TEST_CASE("prepareFrame does nothing while suspended or device-lost") { /* n == 0, !framePrepared() */ }
TEST_CASE("a throwing destroyWindow during a deferred flush propagates from update instead of terminating") {
    // FakePlatform p (throwOnDestroy after setup); A and B detached; A.root().destroyed → ctx.destroyWindow(B);
    // ctx.post([&]{ ctx.destroyWindow(A); });
    // CHECK_THROWS_AS(ctx.update(0), std::runtime_error); ctx.windows().empty(); CHECK_NOTHROW(ctx.update(0))
}
TEST_CASE("update called from a destroyed handler during ~Context does nothing") {
    // a posted job sets a flag; a window's root destroyed handler calls ctx.update(0); scope ends → flag false
}
// test_post.cpp
TEST_CASE("the wake hook runs after the post lock is released") {
    wb::Context ctx; int jobs = 0; bool again = true;
    ctx.setWakeHook([&] { if (std::exchange(again, false)) ctx.post([&] { ++jobs; }); });
    ctx.post([&] { ++jobs; });   // self-deadlocks if the hook ran under the lock
    ctx.update(0); CHECK(jobs == 2);
}
```

- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` fails with "no member named 'prepareFrame'". The `post` test hangs, so run it with `timeout 10`.
- [ ] **Step 3: Implement** as specified. Store `std::vector<FrameOutput> prepared_` and `std::vector<WindowId> preparedIds_`. `render()` uses them only when `preparedIds_` equals the current window ids, in order (a belt-and-braces check alongside the discard points).
- [ ] **Step 4: Run them to verify they pass.**
  - `ctest --test-dir build -R "prepare|wake hook|deferred flush|~Context" --output-on-failure` passes.
  - The whole suite passes under ASan: `cmake --build build-asan && ctest --test-dir build-asan`.
  - Under TSan: `cmake --build build-tsan && ctest --test-dir build-tsan -R post` passes.
- [ ] **Step 5: Commit.** `feat(core): prepareFrame, wake hook outside the post lock, deferred-flush exceptions rethrown`

---

### Task 3: Borrowing renderer: no texture creation inside the host's command buffer

**Files:**
- Modify: `src/sdl3/gpu_core.hpp`, `src/sdl3/gpu_core.cpp`, `src/sdl3/renderer.cpp`, `include/widgetbox/sdl3.hpp`
- Test: `tests/sdl3/gpu/test_gpu_frame.cpp` (new)

**Interfaces:**
- Consumes: Task 2's `Context::prepareFrame`.
- Produces:
  - `std::uint64_t Renderer::gpuTexturesCreated() const`, backed by `GpuCore::texturesCreated()`. It counts successful `SDL_CreateGPUTexture` calls in `GpuCore::createTexture`. The fallback white texture is created in `create()` and is not counted.
  - In borrowing mode, `Renderer::createTexture` called while `cmd_ != nullptr` (between `beginFrame` and the end of `render`) still creates the texture. It logs once per renderer, at `SDL_LOG_CATEGORY_GPU` WARN: `"wb::sdl3: texture created while the host's command buffer is open; call Context::prepareFrame() before acquiring it (see sdl3.hpp)"`.
  - Rewrite the "Known hazard" paragraph in `sdl3.hpp` as **"Frame order (borrowing mode)"**:
    - The order from Decisions, and why: `SDL_CreateGPUTexture` submits on Vulkan and can defragment memory `cmd` uses.
    - `prepareFrame()` creates every texture before `cmd` exists, and `render()` after it creates none.
    - Hosts that call only `paintWindow` must call `ctx.fonts().beginFrame()` once per frame first.
    - The old order works but warns once.
    - `record()` itself creates only buffers, transfer buffers and pipelines, which never submit.

- [ ] **Step 1: Write the failing tests** (GpuFixture, window 64×64, `ctx.setRenderer(f.renderer.get())`).

```cpp
TEST_CASE("prepareFrame creates every texture before the host acquires its command buffer") {
    // MakesTexture (red 1x1) at {0,0,32,64}; ctx.update(0); ctx.prepareFrame();
    // n = f.renderer->gpuTexturesCreated(); cmd = f.acquire(); beginFrame(cmd); setTarget(clear black);
    // ctx.render(); CHECK(gpuTexturesCreated() == n); wait(submit(cmd));
    // px(16,32) == {255,0,0,255} ±2, px(48,32) == {0,0,0,255}
}
#if WB_SDL3_HAS_TEXT
TEST_CASE("a frame that overflows the atlas creates its pages in prepareFrame, also after eviction") {
    // text::install(ctx, {.pageSize = 32, .maxPages = 1}); Label "WidgetBox" fontSize 24
    // two frames, each: update, prepareFrame, n = count, acquire, beginFrame, setTarget, render,
    // CHECK(count == n), submit, wait; frame 2's prepareFrame evicts (count grows during prepareFrame);
    // some pixel inside the label's bounds >= 250 in frame 2
}
#endif
TEST_CASE("the old order without prepareFrame warns once and still draws") {
    // beginFrame then ctx.render() with a MakesTexture → px red, f.gpuWarnings == 1;
    // a second MakesTexture in the next old-order frame → f.gpuWarnings still 1; reset to 0 at the end
}
TEST_CASE("owning-mode texture creation never warns") { /* createOwning; ctx.render() with MakesTexture → 0 warnings */ }
```

- [ ] **Step 2: Run them to verify they fail.** The build fails: there is no `gpuTexturesCreated`.
- [ ] **Step 3: Implement** the counter, the once-only warning flag `warnedLateTexture_` and the doc rewrite.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -L gpu --output-on-failure` passes with a clean validation log.
- [ ] **Step 5: Commit.** `fix(sdl3): borrowing frames create no textures inside the host's command buffer`

---

### Task 4: External GPU textures

**Files:**
- Modify: `include/widgetbox/context.hpp`, `src/core/backend.cpp`, `include/widgetbox/sdl3.hpp`, `src/sdl3/gpu_core.hpp`, `src/sdl3/gpu_core.cpp`, `src/sdl3/renderer.cpp`
- Test: `tests/core/test_external.cpp` (new), `tests/sdl3/gpu/test_gpu_external.cpp` (new)

**Interfaces:**
- Produces:
  - `TextureId Context::createExternalTexture(TextureDesc desc)`:
    - It returns `Invalid` for a non-positive width or height.
    - Otherwise it registers `{desc, no pixels, external = true}` and returns a new id. It makes no renderer call, also while suspended.
    - `updateTexture` ignores external ids. `uploadAllTextures` (setRenderer, resume after deviceLost) skips them, and the suspend replay never marks them stale.
    - `destroyTexture` erases them, requests a redraw and calls `renderer->destroyTexture` (or orphans them while suspended), as for any texture.
  - `Context::Texture` gains `bool external = false`.
  - `void Renderer::setExternalTexture(TextureId id, SDL_GPUTexture* texture)`:
    - It ignores `Invalid` and `TextureId{1}` (and calls `SDL_SetError`).
    - A non-null texture binds it, replacing and releasing any renderer-created texture under `id` and dropping that texture's queued uploads.
    - Null unbinds it.
    - The renderer never releases an external texture, including in `~Renderer`.
  - `TextureId Renderer::registerExternal(Context& ctx, SDL_GPUTexture* texture, int width, int height)`:
    - It returns `Invalid` (with `SDL_SetError`) for a null texture or a non-positive size.
    - Otherwise it is `ctx.createExternalTexture({width, height, PixelFormat::RGBA8})` followed by `setExternalTexture`.
  - `bool Renderer::hasExternalTexture(TextureId) const`. `textureCount()` and `hasTexture()` keep counting only renderer-created textures.
  - `GpuCore::setExternal(TextureId, SDL_GPUTexture*)`, with `std::map<TextureId, SDL_GPUTexture*> externals_`:
    - `textureFor` checks `externals_` after `textures_`.
    - `formatOf` returns `RGBA8` for an external id, so it is drawn in TextureRGBA mode.
    - `destroyTexture` erases the mapping.
    - `createTexture` on a bound id erases the mapping first.
  - `sdl3.hpp` gets the "External textures" doc block: the requirements and the destruction rule from Decisions.

- [ ] **Step 1: Write the failing tests.**

```cpp
// test_external.cpp (core, RecordingRenderer r attached)
TEST_CASE("external textures are never uploaded, updated or replayed") {
    // base = r.createCalls; id = ctx.createExternalTexture({8,8,RGBA8}); id != Invalid; createCalls == base
    // updateTexture(id,0,0,1,1, 4 bytes) → r.updateCalls == 0
    // deviceLost(); resume() → createCalls == base + registeredTextures(ctx) - 1 (every texture but the external)
    // suspend(); resume() → no further calls; a second RecordingRenderer attached later never sees id
}
TEST_CASE("createExternalTexture rejects a non-positive size") {}
TEST_CASE("destroying an external texture tells the renderer and requests a redraw") {}
TEST_CASE("an external texture destroyed while suspended is forgotten by the renderer on resume") {}
// test_gpu_external.cpp
TEST_CASE("a host-rendered texture is drawn with Painter::image") {
    // host 16x16 R8G8B8A8_UNORM, usage SAMPLER | COLOR_TARGET; host cmd: render pass CLEAR {0, 0.5, 0, 0.5}
    // (premultiplied 50 % green), submit + wait; id = renderer->registerExternal(ctx, tex, 16, 16);
    // painter.image(id, {0,0,64,64}, {0,0,1,1}) over opaque black → px(32,32) == {0,128,0,255} ±2
}
TEST_CASE("an unbound or destroyed external texture is skipped and never released by the renderer") {
    // setExternalTexture(id, nullptr) → px(32,32) == clear; rebind → green;
    // ctx.destroyTexture(id) → !hasExternalTexture(id); ctx.setRenderer(nullptr); renderer.reset(); the host then samples tex in its own pass
    // (still green) and releases it; validation log clean
}
TEST_CASE("registerExternal rejects a null texture or a non-positive size") { /* Invalid, registry unchanged */ }
TEST_CASE("an external texture stays bound across deviceLost and resume") { /* still green after resume */ }
```

- [ ] **Step 2: Run them to verify they fail.** The build fails: there is no `createExternalTexture`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "external" --output-on-failure` (core) and `ctest --test-dir build -L gpu` both pass.
- [ ] **Step 5: Commit.** `feat: external GPU textures (Context::createExternalTexture, Renderer::registerExternal)`

---

### Task 5: Live-resize redraw in `wb::App`

**Files:**
- Modify: `src/sdl3/app.cpp`, `src/sdl3/app_detail.hpp`, `include/widgetbox/app.hpp`, `include/widgetbox/sdl3.hpp` (the `onWindowDestroying` paragraph), `tests/CMakeLists.txt`
- Test: `tests/sdl3/test_app.cpp`

**Interfaces:**
- Consumes: Task 2 (the wake hook outside the lock).
- Produces:
  - `bool wb::detail::isLiveResizeExpose(const SDL_Event&)`, in `app_detail.hpp`: `type == SDL_EVENT_WINDOW_EXPOSED && window.data1 == 1`.
  - `App::Impl` gains these members:
    - `SDL_ThreadID owner`
    - `bool busy`, `bool inWatch`
    - `static bool SDLCALL liveResizeWatch(void*, SDL_Event*)`, which uses the gate from Decisions. It always returns true.
    - `void frame(bool forceRedraw)`: steps 4–5 of `iterate`, factored out. `iterate` and the watch share it.
  - `init` adds the watch with `SDL_AddEventWatch` after the wake hook. `~Impl` removes it with `SDL_RemoveEventWatch` before anything else.
  - Set `busy = true` on entry to `iterate`. Clear it only around the `SDL_WaitEventTimeout` call and each `SDL_PollEvent` call (not around `processEvent`). Clear it on exit.
  - `app.hpp` documents the live-resize rule and the frame count (watch frames count).
  - `sdl3.hpp`'s `onWindowDestroying` paragraph adds: "Exception: a host window destroyed without detachWindow is dropped on SDL_EVENT_WINDOW_DESTROYED without onWindowDestroying (see attachWindow)."
  - `tests/CMakeLists.txt` adds `TIMEOUT 120` to the `sdl3: ` discovered tests' PROPERTIES, so a deadlock fails instead of hanging.

- [ ] **Step 1: Write the failing tests** (headless App under `offscreen`; `live(sdlId)` builds `SDL_Event{.window = {SDL_EVENT_WINDOW_EXPOSED, 0, sdlId, 1, 0}}`).

```cpp
TEST_CASE("a live-resize expose on the UI thread renders a frame from the event watch") {
    // app.iterate(false); f0 = frameCount(); SDL_PushEvent(live) → frameCount() == f0 + 1 before any iterate
}
TEST_CASE("an ordinary expose or one pushed from another thread is left to the loop") {
    // data1 = 0 → unchanged, iterate(false) → +1; std::thread pushes live → unchanged after join;
    // iterate(false) → +1
}
TEST_CASE("an expose raised during the App's own update is not handled re-entrantly") {
    // posted job pushes live; iterate(false) → frameCount == f0 + 1 exactly
}
TEST_CASE("posts from worker threads during live-resize frames never deadlock") {
    // 4 std::threads x 2000 posts (atomic counter) while the UI thread pushes 300 live exposes;
    // join; up to 5 iterate(false) until counter == 8000; CHECK(counter == 8000);
    // CHECK(frameCount() >= f0 + 300)
}
TEST_CASE("isLiveResizeExpose") { /* EXPOSED data1 1 → true; data1 0 → false; wake event type → false */ }
```

- [ ] **Step 2: Run them to verify they fail.** The first test reports `frameCount() == f0` (no watch exists yet).
- [ ] **Step 3: Implement** as specified. The watch frame measures dt with `SDL_GetTicksNS` and updates `lastTicks`, the same as `iterate`.
- [ ] **Step 4: Run them to verify they pass.** Run `ctest --test-dir build -R "sdl3: " --output-on-failure`, then `cmake --build build-tsan-sdl3 && ctest --test-dir build-tsan-sdl3 -R "sdl3: .*(live|expose|deadlock)"`. Both pass with no TSan report. As a control, temporarily move the hook call back under the lock in `Context::post`: the deadlock test must time out. Then revert.
- [ ] **Step 5: Manual check (Windows and macOS only; record it for the user).** Dragging `widgetbox_hello_world`'s window edge re-centres the card continuously while dragging. On Linux nothing changes: there is no modal loop, and `data1` is never 1.
- [ ] **Step 6: Commit.** `feat(sdl3): wb::App redraws during live resize via a deadlock-safe event watch`

---

### Task 6: Glyph atlas edge tests

**Files:**
- Test: `tests/text/test_atlas.cpp`
- Modify (only if a test exposes a bug): `src/text/glyph_atlas.cpp`

**Interfaces:**
- Consumes: `wb::text::detail::GlyphAtlas` (`add`, `pages`, `pageSize`), `wb::test::RecordingRenderer::textures`.
- Helper (local to the file): `void checkBorder(const std::vector<std::byte>& page, int pageSize, const AtlasSlot&, int w, int h)`. It converts the uv back to texels, `x0 = uv.x * pageSize`, and `CHECK`s that every texel of the 1-texel ring around `[x0, x0+w) × [y0, y0+h)` is 0, on all 4 sides including the corners.

- [ ] **Step 1: Write the tests.**

```cpp
TEST_CASE("a 1x1 glyph keeps a zero border on all 4 sides") {
    // page 16: add(1,1,{200}) → uv {1/16,1/16,1/16,1/16}; texel (1,1) == 200; checkBorder
}
TEST_CASE("w and h of page minus 2 fit exactly, page minus 1 is rejected") {
    // page 32: add(30,30) → uv.x == 1/32, uv.w == 30/32, checkBorder; add(31,1) and add(1,31) → nullopt,
    // pages().size() unchanged; add(1,1) then opens a second page
}
TEST_CASE("a coverage span shorter than w*h is rejected without an upload") {
    // add(4,4, 15 bytes) → nullopt, r.updateCalls unchanged, one page;
    // add(4,4, 17 bytes) → accepted, the 16 used bytes land, checkBorder
}
TEST_CASE("adjacent glyphs each keep a zero border on all 4 sides") {
    // page 32: three 5x5 glyphs of 255 on one shelf and one 5x5 on the next → checkBorder for all four
}
```

- [ ] **Step 2: Run them.** `ctest --test-dir build -R "text: .*(1x1|minus 2|coverage span|adjacent)" --output-on-failure`. They are expected to PASS against the current atlas. If one fails, the atlas has a bug: fix it in `glyph_atlas.cpp`, rerun, and say so in the commit body.
- [ ] **Step 3: Commit.** `test(text): glyph atlas edge cases (1x1, page-2 and page-1, short coverage, 4-sided border)`

---

### Task 7: Embedded example and embedding guide

**Files:**
- Create: `examples/embedded/main.cpp`, `docs/guides/embedding-sdl3.md`
- Modify: `examples/CMakeLists.txt`, `README.md` (the borrowing paragraph and the examples list)

**Interfaces:**
- Consumes:
  - Task 2's `prepareFrame`
  - Task 4's `registerExternal`
  - `Platform::{attachWindow, processEvent, syncWindows, wakeHook, onWindowCreated, onWindowDestroying, onCloseRequested}`
  - `Renderer::{createBorrowing, beginFrame, setTarget}`
  - `wb::text::install` under `#if WB_SDL3_HAS_TEXT`
- Produces:
  - The executable `widgetbox_embedded`.
  - The ctest `example_embedded_smoke`, with `ENVIRONMENT "SDL_VIDEODRIVER=offscreen;WIDGETBOX_EMBEDDED_SMOKE_ITERATIONS=3"`, `SKIP_RETURN_CODE 77`, `LABELS gpu` and `RESOURCE_LOCK gpu`.
- Example structure (about 220 lines, plain `int main()`, includes `<SDL3/SDL.h>`, `<widgetbox/sdl3.hpp>`, `<widgetbox/widgets.hpp>`):
  1. **Host setup.**
     - `SDL_Init(VIDEO | GAMEPAD)`.
     - The window "WidgetBox embedded", 960×640, `RESIZABLE | HIGH_PIXEL_DENSITY`.
     - `SDL_CreateGPUDevice(SPIRV | DXIL | MSL, false, nullptr)`. On failure it prints `SDL_GetError()` and returns 77.
     - It claims the window. In smoke mode a failed claim switches that window to an offscreen 960×640 `R8G8B8A8_UNORM` target. Outside smoke mode it is an error.
  2. **WidgetBox setup.**
     - `Context`, then `createWindow({.title, .size})`, `platform.attachWindow`, `setPlatform`, `Renderer::createBorrowing(device)`, `setRenderer`, `setWakeHook(platform.wakeHook())` and text install.
     - `onWindowCreated` claims the new SDL window on the **host** device; in smoke mode a failure gives it an offscreen target.
     - `onWindowDestroying` calls `SDL_WaitForGPUIdle` and releases the window.
     - `onCloseRequested`: the main window stops the loop, and others are destroyed with `ctx.destroyWindow`.
  3. **Host scene.**
     - A 256×256 `R8G8B8A8_UNORM` texture (`SAMPLER | COLOR_TARGET`) is cleared each frame to a premultiplied colour that cycles with time. It is registered with `registerExternal`.
     - A `HostView : wb::Widget` paints it with `p.image(id, contentRect, {0, 0, 1, 1})`.
  4. **UI.** A Panel holding the Label "Embedded in a host loop", the HostView (fixed 256×256 layout units), a Button "Tear off" (a detached 360×240 window titled "Torn off" with a Label) and a Button "Quit".
  5. **Loop:**
     1. Drain `SDL_PollEvent` through `processEvent`. `SDL_EVENT_QUIT` stops the loop.
     2. Call `syncWindows`, `ctx.update(realDt)` and `ctx.prepareFrame()`.
     3. `cmd = SDL_AcquireGPUCommandBuffer`, then the host pass on the scene texture.
     4. `renderer.beginFrame(cmd)`. Then, for each mapped window: acquire its swapchain (or use its offscreen target), CLEAR it in a host render pass to the host background `{0.08, 0.09, 0.11, 1}`, and call `setTarget(id, {tex, fmt, w, h, clear = false})`.
     5. `ctx.render()`, then `SDL_SubmitGPUCommandBuffer`.
     - Smoke mode: run N iterations, press "Tear off" programmatically on iteration 1, and exit 0.
  6. **Teardown:** the Context, then the renderer, then the platform (callbacks still set: they capture only the host device, so `~Platform` releases the torn-off windows), then release the host texture, release the main window, destroy the device, destroy the window, then `SDL_Quit`.
- Guide sections (`docs/guides/embedding-sdl3.md`):
  1. Objects and ownership.
  2. The per-frame call order, as a numbered list, with the reason for `prepareFrame`.
  3. Hosts that only call `paintWindow`: call `ctx.fonts().beginFrame()` once per frame, before painting.
  4. The host-side wake hook: what `Platform::wakeHook()` does, or how to write your own (it runs on the posting thread with no Context lock held, is thread-safe and cheap, and may call only `post()`). It wakes `SDL_WaitEvent` loops.
  5. Detached windows on the host device.
  6. Teardown and callback rules, condensed from `sdl3.hpp` (both valid orders and the two "never" rules).
  7. External textures: the requirements, premultiplied alpha, the destruction rule, device loss.
  8. Live resize in a host loop: the four-condition watch from Decisions.
  9. Owning mode as an alternative.

- [ ] **Step 1: Add the smoke ctest first.** It fails because the target does not exist.
- [ ] **Step 2: Write the example.** Run `ctest --test-dir build -R example_embedded --output-on-failure`. It passes, or skips only on a machine with no Vulkan.
- [ ] **Step 3: Manual check on the desktop** (Wayland, then `SDL_VIDEODRIVER=x11`):
  - The UI draws over the host background, and the host texture animates inside the panel.
  - "Tear off" opens a second OS window.
  - Closing it leaves the main window running.
  - With `SDL_GPU` debug enabled, validation reports nothing.
  - Record the results.
- [ ] **Step 4: Write the guide.** Update the README's borrowing paragraph: it adds `prepareFrame` to the call order, links the guide and names `widgetbox_embedded`.
- [ ] **Step 5: Commit.** `docs(examples): embedded SDL3 host example and embedding guide`

---

### Task 8: Install, export and `find_package(WidgetBox)`

**Files:**
- Create: `cmake/WidgetBoxInstall.cmake`, `cmake/WidgetBoxConfig.cmake.in`, `tests/consumer_install/CMakeLists.txt`, `tests/consumer_install/main.cpp`, `tests/consumer_install/check.cmake`
- Modify: `CMakeLists.txt`, `cmake/WidgetBoxTextDeps.cmake`, `cmake/WidgetBoxSDL3.cmake`, `src/text/CMakeLists.txt`, `src/sdl3/CMakeLists.txt`, `tests/CMakeLists.txt`, `README.md`

**Interfaces:**
- Produces:
  - `option(WIDGETBOX_INSTALL "Generate install rules and the WidgetBox CMake package" ${_wb_top})`.
  - Export names `core`, `text` and `sdl3` (via `EXPORT_NAME`) under `NAMESPACE widgetbox::`, in one export set `WidgetBoxTargets`. Fetched internals use `EXPORT_NAME wb_freetype` and `wb_harfbuzz`, and their archives install to `${CMAKE_INSTALL_LIBDIR}/widgetbox`.
  - `widgetbox_core` include dir: `$<BUILD_INTERFACE:.../include>` plus `$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>`. `wb_harfbuzz`'s include dir is wrapped in `$<BUILD_INTERFACE:...>`.
  - Installed files:
    - `include/widgetbox/**` goes to `${CMAKE_INSTALL_INCLUDEDIR}/widgetbox`.
    - `WidgetBoxTargets.cmake`, `WidgetBoxConfig.cmake` and `WidgetBoxConfigVersion.cmake` (`SameMinorVersion`, while the project is 0.x) go to `${CMAKE_INSTALL_LIBDIR}/cmake/WidgetBox`.
    - `LICENSE` and `third_party/inter/OFL.txt` go to `${CMAKE_INSTALL_DATADIR}/doc/WidgetBox`.
  - Config template variables: `@WB_INSTALLED_COMPONENTS@` (a subset of `core;text;sdl3`), `@WB_TEXT_DEPS@` (`fetched` or `system`) and `@WB_HARFBUZZ_KIND@` (`config` or `pkgconfig`, only for `system`).
  - Config behaviour:
    - `include(CMakeFindDependencyMacro)`.
    - Text, fetched: `find_dependency(Threads)`.
    - Text, system: `find_dependency(Freetype)`, then `find_dependency(harfbuzz CONFIG)` or `find_dependency(PkgConfig)` plus `pkg_check_modules(wb_hb REQUIRED IMPORTED_TARGET harfbuzz)`.
    - sdl3: `find_dependency(SDL3 3.2 CONFIG)`.
    - Then `include(WidgetBoxTargets.cmake)`.
    - For each requested component: set `WidgetBox_<c>_FOUND` from `TARGET widgetbox::<c>`. A missing required component sets `WidgetBox_FOUND FALSE` and `WidgetBox_NOT_FOUND_MESSAGE` to `WidgetBox component '<c>' is not installed (installed: <list>)`. No components means all installed ones.
  - Gating, decided in `WidgetBoxInstall.cmake`:
    - text is installed if FreeType and HarfBuzz are each either fetched (`freetype` / `wb_harfbuzz`) or `IMPORTED`.
    - sdl3 is installed if `WB_SDL3_TARGET` is fetched or `IMPORTED`, and text is installed whenever `TARGET widgetbox_text` exists.
    - Each skip prints `WidgetBox: not installing <c>: <reason>`.
  - Fetch changes:
    - When `WIDGETBOX_INSTALL` is ON, both fetch blocks omit `EXCLUDE_FROM_ALL`, and the SDL block sets `SDL_INSTALL ON`. When it is OFF, both are unchanged from 1c-1.
    - FreeType keeps `SKIP_INSTALL_ALL ON`: WidgetBox installs only its archive, never FreeType's own package.
  - The ctest `widgetbox_consumer_find_package` (LABELS consumer, TIMEOUT 1800) runs `check.cmake` with `-DBIN=${CMAKE_BINARY_DIR} -DCONFIG=$<CONFIG> -DSTAGE=${CMAKE_CURRENT_BINARY_DIR}/install-stage -DGENERATOR -DCXX_COMPILER -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/consumer_install`. It is added only when `WIDGETBOX_INSTALL AND TARGET widgetbox_sdl3`.

- [ ] **Step 1: Write the failing consumer test.**
  - `tests/consumer_install/CMakeLists.txt`:
    - `find_package(WidgetBox 0.1 CONFIG REQUIRED COMPONENTS sdl3)`, plus `OPTIONAL_COMPONENTS text`.
    - `add_executable(consumer main.cpp)` linked to `widgetbox::sdl3`.
    - `target_compile_definitions(consumer PRIVATE WB_CONSUMER_TEXT=$<BOOL:${WidgetBox_text_FOUND}>)`.
    - Under `WB_CONSUMER_BOGUS`, it requests `COMPONENTS bogus` instead.
  - `main.cpp`:
    - It runs `wb::App app{wb::AppOptions{.headless = true}}` and adds a Label "Installed".
    - `iterate(false)` 3 times, then `frameCount() >= 1`.
    - If `WB_CONSUMER_TEXT`, the font provider is `wb::text::FontSystem`.
    - `WB_SDL3_HAS_TEXT == WB_CONSUMER_TEXT`.
    - It returns 0.
  - `check.cmake`:
    1. `file(REMOVE_RECURSE STAGE)`, then `cmake --install BIN --prefix STAGE --config CONFIG`.
    2. Configure SOURCE in `STAGE-build` with `-DCMAKE_PREFIX_PATH=STAGE -DFETCHCONTENT_FULLY_DISCONNECTED=ON`, then build.
    3. Run `consumer` with `SDL_VIDEODRIVER=offscreen`, and require exit 0.
    4. If `STAGE/lib*/cmake/SDL3` exists, require `SDL3_DIR` in the consumer's cache to start with `STAGE`.
    5. Require `STAGE/lib*/widgetbox/` to contain the FreeType archive when `widgetbox::wb_freetype` is exported.
    6. Reconfigure with `-DWB_CONSUMER_BOGUS=ON`, and require failure with output containing `WidgetBox component 'bogus' is not installed`.
- [ ] **Step 2: Run it to verify it fails.** `ctest --test-dir build -R find_package --output-on-failure` fails: the install step reports no install rules, or `WidgetBoxConfig.cmake` is not found.
- [ ] **Step 3: Implement** the files and changes as specified. Put the install logic in `cmake/WidgetBoxInstall.cmake`, included at the end of the root `CMakeLists.txt` when `WIDGETBOX_INSTALL` is ON.
- [ ] **Step 4: Run it to verify it passes on every dependency path.**
  1. Run `cmake --build build && ctest --test-dir build -R consumer --output-on-failure`. It uses system SDL3 and fetched FreeType/HarfBuzz.
  2. Configure `-DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON` in `build-sdl-fetch`, then build and run `ctest -R find_package`. SDL3 is fetched and installed, and the `SDL3_DIR` check applies.
  3. Run `cmake -S . -B build-sysdeps -G Ninja -DWIDGETBOX_USE_SYSTEM_DEPS=ON && cmake --build build-sysdeps && ctest --test-dir build-sysdeps -R find_package`. The config re-finds the system deps.
  4. Run `cmake -S . -B build-noinstall -G Ninja -DWIDGETBOX_INSTALL=OFF`. It configures with no install rules, and the existing `widgetbox_consumer_reuses_*` tests still pass.
- [ ] **Step 5: Update the README.** Add an "Installing and find_package" section with the install command, the consumer snippet (`find_package(WidgetBox CONFIG REQUIRED COMPONENTS sdl3)` / `target_link_libraries(app PRIVATE widgetbox::sdl3)`), the component list, the internal-archive note, and the rule that WidgetBox libraries are static.
- [ ] **Step 6: Commit.** `build: install/export WidgetBox as a CMake package with core, text and sdl3 components`

---

### Task 9: CI workflow, job driver and local verification

**Files:**
- Create: `tools/ci/run.cmake`
- Modify: `.github/workflows/ci.yml` (rewrite), `tests/CMakeLists.txt` (shader-check `TOOLS_DIR`), `README.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Produces:
  - **The driver.** `cmake -DJOB=<job> [-DCC=<c>] [-DCXX=<c++>] [-DBUILD_DIR=<dir>] -P tools/ci/run.cmake`.
    - `BUILD_DIR` defaults to `build-ci-<job>`. The driver configures, builds and tests, failing on the first non-zero step and echoing every command before it runs.
    - For the Ninja jobs it passes `-DCMAKE_C_COMPILER=CC -DCMAKE_CXX_COMPILER=CXX` when they are given.
    - Job table:

| JOB | Configure (after `-S . -B BUILD_DIR`) | Test |
|---|---|---|
| `default` | `-G Ninja -DCMAKE_BUILD_TYPE=Release` | `ctest -LE gpu --output-on-failure -j 4` |
| `shaders` | `default` + `-DWIDGETBOX_CHECK_SHADERS=ON` | as `default` (includes `widgetbox_shaders_up_to_date`) |
| `lavapipe` | `-G Ninja -DCMAKE_BUILD_TYPE=Debug -DWIDGETBOX_USE_SYSTEM_DEPS=ON` | `ctest -L gpu --output-on-failure` with `WB_REQUIRE_GPU=1`, then `ctest -LE gpu --output-on-failure -j 4` |
| `tsan` | `-G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_FLAGS=-fsanitize=thread -DCMAKE_CXX_FLAGS=-fsanitize=thread -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=thread -DWIDGETBOX_BUILD_EXAMPLES=OFF -DWIDGETBOX_INSTALL=OFF` | `ctest -LE "gpu\|consumer" --output-on-failure -j 4` with `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1` |
| `msvc` | `-G "Visual Studio 18 2026" -A x64` | build `--config Release`; `ctest -C Release -LE gpu --output-on-failure -j 4` |
| `macos` | as `default` | as `default`, then for S in `ui.vert`, `ui.frag`: `xcrun -sdk macosx metal -x metal -c src/sdl3/shaders/compiled/S.msl -o BUILD_DIR/S.air`. Before that, if `xcrun -sdk macosx metal --version` fails, run `xcodebuild -downloadComponent MetalToolchain`. |

  - **Tests change.** `widgetbox_shaders_up_to_date` passes `-DTOOLS_DIR=${CMAKE_BINARY_DIR}/shadertools`.
  - **Workflow** (`on: [push, pull_request]`, `permissions: contents: read`, `concurrency` cancelling superseded runs of the same ref). Every `uses:` is pinned to a full commit SHA from the pins table, with the tag in a trailing comment. The jobs:

| Job id | Runner / container | Toolchain setup | Driver call |
|---|---|---|---|
| `linux-gcc16` | `ubuntu-26.04`, container `gcc:16.2@sha256:3f73339bf0d3d64081cac3f6d9fdafc6dd4cef2b9c49e0a09f91e97cb0eb139a` | `apt-get update && apt-get install -y cmake ninja-build git pkg-config` + the SDL package list below | `JOB=default CC=gcc CXX=g++` |
| `linux-clang23` | `ubuntu-26.04` | download `llvm.sh` from the pinned URL, `echo "<sha>  llvm.sh" \| sha256sum -c`, `sudo bash llvm.sh 23`; `sudo apt-get install -y ninja-build` + SDL packages; `actions/cache` on `build-ci-shaders/shadertools` keyed by `hashFiles('tools/compile_shaders.cmake')` | `JOB=shaders CC=clang-23 CXX=clang++-23` |
| `linux-min-gcc15` | `ubuntu-26.04` | SDL packages | `JOB=default CC=gcc-15 CXX=g++-15` |
| `linux-min-clang20` | `ubuntu-26.04` | SDL packages | `JOB=default CC=clang-20 CXX=clang++-20` |
| `linux-lavapipe` | `ubuntu-26.04` | pinned `llvm.sh` (Clang 23); `mesa-vulkan-drivers vulkan-validationlayers libsdl3-dev libfreetype-dev libharfbuzz-dev ninja-build`; `VK_DRIVER_FILES` = the first `/usr/share/vulkan/icd.d/lvp_icd*.json` | `JOB=lavapipe CC=clang-23 CXX=clang++-23` |
| `linux-tsan` | `ubuntu-26.04` | pinned `llvm.sh`; SDL packages; `sudo sysctl vm.mmap_rnd_bits=28` (TSan on Ubuntu's high-entropy ASLR) | `JOB=tsan CC=clang-23 CXX=clang++-23` |
| `windows-msvc` | `windows-2025-vs2026` | none | `JOB=msvc` |
| `windows-mingw` | `windows-2025-vs2026`, `shell: msys2 {0}` | `msys2/setup-msys2` UCRT64 with `mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf}` | `JOB=default` |
| `macos-appleclang` | `macos-26` | none (Ninja and CMake preinstalled) | `JOB=macos` |

  - **SDL package list** (Ubuntu and Debian, for fetched SDL): `libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libdrm-dev libgbm-dev libegl-dev libdbus-1-dev libudev-dev libwayland-dev wayland-protocols libdecor-0-dev libvulkan-dev`.

- [ ] **Step 1: Write `tools/ci/run.cmake` and run it locally for every Linux job this machine can reproduce.** Each must pass:
  - `cmake -DJOB=default -DCC=gcc -DCXX=g++ -P tools/ci/run.cmake` (GCC 16.2, the container's compiler)
  - `cmake -DJOB=shaders -DCC=clang -DCXX=clang++ -P tools/ci/run.cmake` (Clang 23; builds the pinned shader tools and reports all 6 identical)
  - `cmake -DJOB=tsan -DCC=clang -DCXX=clang++ -P tools/ci/run.cmake`
  - `lavapipe`: if `/usr/share/vulkan/icd.d/lvp_icd*.json` exists, run `VK_DRIVER_FILES=<it> cmake -DJOB=lavapipe -DCC=clang -DCXX=clang++ -P tools/ci/run.cmake`. Otherwise run the same command without `VK_DRIVER_FILES` (system deps, real GPU), and note that lavapipe itself (Arch package `vulkan-swrast`, which needs sudo, so the user's call) is verified on first push.
- [ ] **Step 2: Write `.github/workflows/ci.yml`** as tabled. The steps call the driver only; no build logic lives in YAML.
- [ ] **Step 3: Lint and check every pin locally.**
  - **actionlint.** Download it into `build-ci-tools/` and run `sha256sum -c` against the pinned hash. Then `build-ci-tools/actionlint .github/workflows/ci.yml` must report 0 findings (it runs shellcheck on `run:` blocks only if shellcheck is installed; note which).
  - **llvm.sh.** `curl -sSfL <pinned URL> | sha256sum` equals the pin.
  - **Action SHAs.** `git ls-remote https://github.com/actions/checkout refs/tags/v7.0.1` (and likewise for cache and setup-msys2) resolves to the pinned SHA. If the tag is annotated, compare with `^{}`.
  - **Container digest.** `curl -sSfL https://hub.docker.com/v2/repositories/library/gcc/tags/16.2` contains the pinned amd64 digest.
- [ ] **Step 4: Record what only a push can verify.** These are verified on first push: `windows-msvc`, `windows-mingw`, `macos-appleclang` (including `metal -c`), `linux-min-gcc15`, `linux-min-clang20`, the container's apt step in `linux-gcc16`, and `linux-lavapipe` unless Step 1 ran it.
  - Put this list in the task report, and say that **pushing is the user's call**. Do not push.
  - The first push's failures are fixed in follow-up commits on this branch.
  - If GCC 15 or Clang 20 fails and the fix is not small, raise the README minimum to the version CI proves instead.
- [ ] **Step 5: Update the README and the follow-ups note.**
  - README "Compiler minimums": add "CI builds and tests every one of these except the NDK (plan 1d), plus GCC 16.2 and Clang 23".
  - Notes file: append "→ 1c-2 Task N" or "→ out of scope (reason)" to every item in the disposition table below.
- [ ] **Step 6: Commit.** `ci: first CI with GCC, Clang, MSVC, MinGW, Apple Clang, lavapipe and TSan jobs`

---

## Follow-up disposition (every 1c-2 item)

| Item (source) | Where |
|---|---|
| Android and iOS CI build jobs (spec §8) | Out of scope: Layer 1d (mobile), which adds the Gradle and Xcode projects they build |
| Embedded example: the host owns the window, device and loop, uses the borrowing renderer on its swapchain, tears off a window (1c-1 plan §1) | Task 7 |
| Embedded guide: call order, `fonts().beginFrame()` for paintWindow-only hosts, host wake hook (1c-1 plan §1; notes "Embedded-mode docs") | Task 7 (guide); Task 3 (`sdl3.hpp` frame-order doc) |
| External GPU textures: `createExternalTexture`, `setExternalTexture`, `registerExternal`, core and GPU tests (1c-1 plan §2; notes 1c) | Task 4 |
| Borrowing-mode Vulkan texture creation hazard (notes line 24) | Task 2 (`prepareFrame`), Task 3 (the guarantee, warning, tests and doc). Deferring into `record()` was rejected (Decisions). |
| install/export, `WidgetBoxConfig.cmake`, components, `find_dependency(SDL3)`, consumer test (1c-1 plan §3; notes "Packaging") | Task 8 |
| PRIVATE FreeType/`wb_harfbuzz` in the export (1c-1 plan §3; notes) | Task 8 (exported as internals, verified by spike 1) |
| `BUILD_SHARED_LIBS`: static only, STATUS message, DLL exports deferred (1c-1 plan §3; notes) | Task 1 |
| MinGW `-mbig-obj` untested (1c-1 plan §3; notes) | Task 1 (flag on every target), Task 9 (`windows-mingw` job) |
| Pin `llvm.sh` (1c-1 plan §4; notes 1c) | Task 9 (commit URL plus SHA256) |
| CI has never run (notes 1c) | Task 9 |
| SDL3-enabled matrix with X11/Wayland dev packages (1c-1 plan §4) | Task 9 (all Linux jobs build SDL; the package list is pinned) |
| Ubuntu lavapipe job, `-L gpu`, `WB_REQUIRE_GPU=1`, validation layers (1c-1 plan §4) | Task 9 |
| `WIDGETBOX_CHECK_SHADERS=ON` on Linux, with the tools dir in the binary dir (1c-1 plan §4) | Task 9 |
| macOS `xcrun metal -c` over the committed `.msl` (1c-1 plan §4) | Task 9 (`macos` job) |
| MSVC and Apple Clang never compiled; first fixes (1c-1 plan §4; notes 1c) | Task 1 (proxy flags, checklist, jthread), Task 9 (jobs; verified on first push) |
| TSan job, `-LE gpu`, `tsan.supp` (brief) | Task 9 |
| Live-resize redraw on Windows and macOS (1c-1 plan §5) | Task 5 (plus the wake-hook change in Task 2) |
| Atlas edge tests: 1×1, page−2 and page−1, short span, 4-sided border (1c-1 plan §6; notes 1b) | Task 6 |
| `~DispatchGuard` terminates on a throwing deferred destroy (re-review leftover) | Task 2 |
| `onWindowDestroying` doc misses the `SDL_EVENT_WINDOW_DESTROYED` exception (re-review leftover) | Task 5 |
| test_platform OVERRIDE hint needs a scope guard (re-review leftover) | Task 1 |
| `update()` from a destroyed handler drains posts mid-teardown (small) | Task 2 |
| `~Context` loops forever if teardown handlers keep creating windows (small) | Out of scope: it needs a policy for `createWindow` during teardown (throw or refuse), and this plan changes no teardown path that reaches it |
| Canvas `<=` overflow; throw in an Up handler keeps the capture; `buttonBit` negative buttons; weak tests; colour tests in test_geometry (small) | Out of scope: their files (layout.cpp, input.cpp, and tests this plan does not edit) are untouched |
| Glyph shrink keeps 4 subpixel buckets (1b small) | Out of scope: the cache key is computed before rasterization, so the fix needs a size probe. It wastes atlas space only. |
| Zero-width control character blocks trailing-space trimming (1b small) | Out of scope: `src/text/layout.cpp` is untouched |
