# Continuous integration

`.github/workflows/ci.yml` runs 12 jobs on every push to `main` and every pull request. Each job calls `tools/ci/run.cmake`, which holds the job's exact configure, build and test commands, so any job that can run on your machine runs the same way locally.

## The jobs and what each proves

| Job | Proves |
|---|---|
| `linux-gcc16` | Builds and tests with GCC 16.2 (the current compiler), from the official GCC image. |
| `linux-clang23` | Builds and tests with Clang 23, and the committed shader bytecode matches the GLSL sources. |
| `linux-min-gcc15` | Builds and tests with GCC 15, the README's minimum. |
| `linux-min-clang20` | Builds and tests with Clang 20, the README's minimum. |
| `linux-lavapipe` | The GPU tests and the embedded example run on Mesa's software Vulkan driver with the validation layers, against the system SDL3, FreeType and HarfBuzz. CI only: there is no software Vulkan device in the default local run. |
| `linux-nocode` | The toolkit without parts of it: `-DWIDGETBOX_CODE=OFF` with SDL3 and the examples, then `widgetbox::code` with `-DWIDGETBOX_TEXT=OFF`, through the consumer-install check. |
| `linux-tsan` | The test suite under ThreadSanitizer. |
| `windows-msvc` | Visual Studio 2026 (MSVC, multi-config). CI only. |
| `windows-mingw` | MSYS2 UCRT64 GCC, which exercises `-mbig-obj`. |
| `macos-appleclang` | Apple Clang and Apple's libc++, plus `metal -c` over the committed `.msl` shaders. CI only. |
| `android` | NDK r30 builds the library and both app `.so` files (arm64-v8a), Gradle builds the APKs (x86_64), and `tools/mobile/android_smoke.sh` runs the hello world, the smoke app and the Vulkan smoke app (mode vulkan), then the game UI's tour (mode game) on its SDL3 host and then its Vulkan host, on an emulator the job starts and kills itself. The runner's Android emulator is CI only (locally the same job uses the isolated `widgetbox-test` AVD on port 5580). |
| `ios` | Xcode builds both apps and the game UI for the simulator, and `tools/mobile/ios_smoke.sh` runs them headless on a simulator device it creates and deletes: the game UI runs its headless tour (mode game). CI only. Headless because the hosted runner's simulator has no GPU that SDL_GPU Metal accepts, so Metal rendering on iOS is not verified by CI; the manual checklist (docs/guides/mobile.md, section 10) has not been run yet. |

Pull requests and pushes run all 12. A manual run (`workflow_dispatch`) takes a `jobs` input, a comma-separated list of job ids with no spaces, or `all`; jobs not named show as skipped.

Two more jobs build the store packages ([packaging](packaging.md), section 7). They run only when a dispatch names them, never on a push, a pull request or `jobs=all`:

| Job | Proves |
|---|---|
| `android-store` | The hello world's and the game UI's release `.aab` and `.apk` through their generated Gradle projects (the game UI's theme asset is checked in both), signed (a throwaway key unless the keystore secrets are set) and checked with `apksigner`, `jarsigner` and `aapt2`, plus the packaging fixture's debug APK. No device; also runs locally. |
| `ios-store` | The hello world's and the game UI's unsigned `.xcarchive` and `.ipa` (`<app>_xcarchive`, `<app>_ipa`; the game UI's theme asset is checked too), checked by `tools/ios/check_archive.cmake`. CI only. |

`.github/workflows/nightly.yml` runs them every night, with the `android` and `ios` jobs' extended device steps, through `ci.yml`'s `workflow_call`, but only when `main` changed since the last completed nightly run; a manual dispatch (`gh workflow run nightly --ref main`) always runs. To run one store job alone: `gh workflow run ci --ref main -f jobs=android-store`.

## Reproducing a job locally

```
cmake -DJOB=<job> [-DCC=<c>] [-DCXX=<c++>] [-DBUILD_DIR=<dir>] [-DSKIP_DEVICE=ON] -P tools/ci/run.cmake
```

`JOB` is one of `default`, `shaders`, `lavapipe`, `tsan`, `nocode`, `msvc`, `macos`, `libcxx`, `android`, `ios`, `android-store`, `ios-store`; the build goes to `build-ci-<JOB>` unless `BUILD_DIR` says otherwise. Every command is echoed, and the first failure stops the job. Run jobs one at a time, and never run `android` next to anything else.

- Non-GPU `ctest` runs on Linux unset `DISPLAY` and `WAYLAND_DISPLAY`, as on the runners, so a test that secretly needs a display fails locally too.
- `JOB=libcxx` builds with Clang and libc++ (`-stdlib=libc++`): the local stand-in for the `macos-appleclang` job. It exists only locally.
- A machine that has system Vulkan headers hides the failures of one that has not. To build the way a bare runner does: `cmake -S . -B build-fetched-vk -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_DISABLE_FIND_PACKAGE_Vulkan=ON -DCMAKE_DISABLE_FIND_PACKAGE_VulkanHeaders=ON -DWIDGETBOX_BUILD_EXAMPLES=OFF`, then `cmake --build build-fetched-vk` and `ctest --test-dir build-fetched-vk -L consumer --no-tests=error`.
- Always confirm the build exits 0 before `ctest`, and pass `--no-tests=error`: ctest never reconfigures, and `-R` with no match exits 0.

## The stage-end rule

After a stage's `git push origin main` (without `[skip ci]`), read the run it started:

```
cmake -DWAIT=ON -P tools/ci/main_status.cmake
```

The script reads the latest `main` push run of the `ci` workflow with `gh` (it needs `gh` installed and authenticated), prints one line per job (`<name>: <conclusion> [<first failed step>]`) and a verdict. With `-DWAIT=ON` it polls every 60 seconds (at most 120 polls) until the run completes, and also waits for a run for `origin/main` to appear right after a push.

| Exit | Verdict | Meaning |
|---|---|---|
| 0 | `GREEN` | completed, every job succeeded, the run is for `origin/main` |
| 1 | `RED` | a job failed, was cancelled or skipped (`CANCELLED/SKIPPED`), or no job ran (`NOTHING RAN`: zero jobs, or all filtered out) |
| 2 | `PENDING` | queued or in progress |
| 3 | `NOT STARTED` | failed jobs with no steps: billing or runner capacity, not code (cancelled or skipped jobs are not this) |
| 4 | `STALE` | the latest run is not for `origin/main`; the line says how that run ended (`was RED`, `was GREEN`), so treat `was RED` as an open item |
| 5 | `UNAVAILABLE` | `gh` missing or not authenticated, `git fetch origin main` failed (so `origin/main` may be behind), or git cannot resolve `origin/main` |

A push with `[skip ci]` in its message creates no run, so between filtered rounds the default mode reports `STALE` by design, and that is not an open item. A round's dispatched run is read by id:

```
cmake -DWAIT=ON -DRUN=<id> -P tools/ci/main_status.cmake
```

Jobs the filter skipped print as `skipped (filtered)` and do not count; the verdict names the jobs that ran (`GREEN (filtered: windows-msvc)`) and never stands for the whole matrix. Only a full GREEN run ends a CI repair.

Report the verdict and the per-job lines to the user. Treat `RED`, `NOT STARTED` and, outside rounds, `STALE` as an open item for the next stage: its first task fixes it, or the user explicitly defers it.

`tests/tools/check_main_status.cmake` runs the script against recorded `gh` output in `tests/tools/ci_status/` (ctest `widgetbox_ci_main_status`, no network).

## Docs

`.github/workflows/docs.yml` builds the Doxygen API reference on every push to `main` and every pull request (and on `workflow_dispatch`). It is separate from `ci.yml`, so the 12-job matrix does not run for it. The `build` job downloads the exact Doxygen release pinned in the workflow (`DOXYGEN_VERSION`, with its tarball's SHA-256 in `DOXYGEN_SHA256`), puts it first on `PATH`, and runs `cmake -DJOB=docs -P tools/ci/run.cmake`. That job configures `build-ci-docs` with only the docs on (no backends, examples, text, code or native module), builds `widgetbox_docs_check` (the site, then the undocumented-entry gate) and runs `ctest -R widgetbox_docs` (site, links, build and the gate's own tests). The site, `build-ci-docs/docs/html`, is uploaded as a Pages artifact. Locally the job uses whatever `doxygen` is on `PATH` and prints its version; a different version from the pinned one can show a different warning set.

The pin matters because the gate fails on any warning other than the baselined undocumented entries. To move to a new Doxygen: download the release tarball once, compute its SHA-256, change both values in `docs.yml`, run the local job with that version first on `PATH`, and fix any new warnings in the same commit.

### The baseline

`docs/undocumented.txt` lists the public entries that are allowed to have no documentation comment yet. The gate fails on any undocumented entry that is not listed (a new one), and on any listed entry that is now documented or gone (a stale line), and on any other Doxygen warning, so a new entry cannot slip in and a fixed one cannot linger. When you document entries, or move or rename them, regenerate it:

```
cmake --build build-ci-docs --target widgetbox_docs_baseline
```

(the gate's failure output lists the entries involved). Commit the new file with the change that caused it. Adding a line to hide a new undocumented entry is the thing the gate exists to prevent: document the entry instead.

### Turning Pages on

The `deploy` job runs only on `main`, and only when both switches are set:

1. In the repository's Settings, Pages, set Source to GitHub Actions.
2. Set the repository variable `WB_PAGES_ENABLED` to `true` (Settings, Secrets and variables, Actions, Variables).

Until then the workflow builds and checks every push but does not deploy, so it can land while the repository is private. GitHub Pages on a private repository needs a paid plan, and the site it serves is public either way, so enabling Pages is the same decision as publishing the docs.

## Billing and minutes

The repository is private, so every job is billed. A full run of all 12 jobs costs roughly 650-700 billed minutes: about 168 Linux minutes, the two Windows jobs at 2x (MSYS2 around 36 minutes, so about 72 billed) and the two macOS jobs at 10x. If a payment fails or the spending limit is reached, GitHub marks the jobs failed without starting a single step; the script reports that as `NOT STARTED`. Check the account's billing page and spending limit, then re-run. Filtered rounds (`-f jobs=...`) and `[skip ci]` pushes exist to spend minutes only on the jobs being fixed.
