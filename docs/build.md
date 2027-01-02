# Building Ariamist

[Overview](../README.md) · [User guide](usage.md) · [Desktop updates](updates.md) · [Platform matrix](release-matrix.md)

## Prerequisites

- Git, network access for the first build and the `huxerui` CLI on `PATH` (CLI 0.9.7 tested).
- CMake 3.20+ and a compiler supporting C++23 or later. For named modules on Linux, use CMake 3.28+, Ninja 1.11+, and GCC 15+ or Clang 16+ with `clang-scan-deps`.
- For Linux, install GTK 4, GLib 2 with GIO, libepoxy, libsoup 3, libsecret, libpulse, Poppler GLib, CUPS and GStreamer 1.24+ (app, audio, video) development packages. The optional title-bar effect uses the [GTK GStreamer backend](https://packages.ubuntu.com/noble/libgtk-4-media-gstreamer), MP4 demuxing and an H.264 decoder. The static icon remains available if playback fails. The [platform workflow](../.github/workflows/linux.yml) lists the Ubuntu packages. On Ubuntu 24.04 with LLVM 20, the workflow extracts the missing `libunwind.pc` metadata from `libunwind-dev` into a temporary search path. Check `pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-audio-1.0 gstreamer-video-1.0` before building. The Linux test suite also uses Python 3 with SQLite and the OpenSSL 3 CLI for temporary test signatures.
- Desktop computer control uses AT-SPI over GIO on Linux. Install X11 and XTest development files (`libX11-devel libXtst-devel` on Fedora or `libx11-dev libxtst-dev` on Ubuntu). Wayland screen control requires the RemoteDesktop and ScreenCast portals, PipeWire and its GStreamer plugin (`pipewire-gstreamer` or `gstreamer1.0-pipewire`). Windows and macOS use HuxerUI Lib-ScreenCapture with native accessibility APIs. The offline `ariamist.computer-control` test uses a simulated device, with no real desktop input or capture.
- Linux packaging requires binutils. Install `file` and `dpkg-dev` for deb, or `rpm-build` on Fedora / `rpm`, `rpm2cpio` and `cpio` on Ubuntu for RPM. AppImage bundling additionally requires patchelf 0.19.0+. System DEB and RPM packages only bundle the app binary, its resources and HuxerUI's own `libhuxerui.so`; system libraries (GTK 4, WebKitGTK, GStreamer, soup, libc++/libstdc++, etc.) are left to the package manager via `dpkg-shlibdeps` (`Depends`) and RPM auto `Requires`, with GStreamer/RSVG plugin packages declared for loaded plugins.
- Linux builds link system FreeType before PDFium for both the app and the tests. PDFium also exports FreeType symbols. Loading its copy first can make GTK render variable CJK fonts at the thinnest weight. In `readelf -d <executable>`, check that `libfreetype.so.6` precedes `libpdfium.so` in the list of needed libraries.
  - Track [HuxerUI/Lib-PDF#2](https://github.com/HuxerUI/Lib-PDF/pull/2) for the upstream fix. Once the resolved dependency includes it, test without the link-order workaround. Remove it only after confirming that regular and bold Noto Sans CJK SC render at distinct weights on Fedora and PDF previews still work.
- Check host readiness with `huxerui doctor <platform>`.

Supported toolchains enable named modules by default. GCC 14.2 rejects shared declarations across the module interfaces, so GCC 14 defaults to the C++23 header path. Fedora uses GCC 16.2 for local module tests. The UI stays in a regular `.cpp` file and imports `ariamist.agent`. Configure CMake with `-DARIAMIST_USE_MODULES=OFF` to use the same API through its header when module scanning is unavailable. Both paths require C++23.

## Build and Run

```bash
huxerui build linux
huxerui run linux
```

Replace `linux` with `windows`, `macos`, `web`, `android`, or `ios` on supported hosts.

For desktop development, run `./run.sh` on Linux or macOS, or `./run.ps1` in PowerShell on Windows. Both scripts default to Debug. They reuse the most recently built matching executable and run an incremental build if its CMake cache is available. If no matching executable exists, the script runs `huxerui build` first. A failed build stops the launch.

- Skip compilation with `./run.sh --no-build` or `./run.ps1 -NoBuild`.
- Pass `release` to select Release or `auto` to launch the newest existing Debug or Release build without rebuilding. Set `ARIAMIST_BIN` to launch a specific binary directly.

Debug allows multiple desktop processes. Other configurations keep single-instance activation. The launchers use the normal application data directory, so concurrent processes share the same local profile.

The workspace uses Huxer Design and follows the system light/dark setting. On desktops, minimize hides the window when a system tray is available. Activate the tray icon to restore it. The tray menu can also start a chat or quit. Closing the window drains the runtime and exits. Without a tray, minimize uses the native window manager.

Windows and macOS builds apply the [tray theme patch](../cmake/huxerui-tray-theme.patch) to the build-managed HuxerUI checkout. The patch passes the active theme to the native menu. Windows also applies the [tray icon patch](../cmake/huxerui-tray-icons.patch) to draw transparent icons with the themed menu background. Linux publishes its menu through D-Bus for the desktop to render.

The [Ariamist SVG](../platform/linux/package/ariamist.svg) is the master icon. After editing it, run `node tools/icons.mjs` with the `cairosvg` CLI on PATH and commit the generated platform and installer assets together. Normal builds use the checked-in assets.

The desktop file viewer, editor and workspace tools share Lib-Office with its Print and Media integrations. On Windows, CMake enables MSVC’s `/bigobj` for the Office target because the generated ribbon exceeds the standard COFF section limit. On macOS, Office dependencies use the system archiver and indexer to keep their archives compatible with the Apple linker.

On Ubuntu, install `libpoppler-glib-dev` and `libcups2-dev` for Print. On Fedora use `poppler-glib-devel` and `cups-devel`. Windows and Linux also use Lib-PDF and its PDFium runtime. Linux DEB and RPM packages install PDFium alongside HuxerUI in the application's private library directory. macOS uses Core Graphics and ImageIO so the viewer can run on macOS 12.

To verify previews, open an authorized folder containing an SVG, a static HTML document, an audio or video clip, a two-page PDF and Office documents. Switch to source and back, change pages and sheets, and revoke access while a file is open. The previous content should disappear.

Run `ctest --test-dir build -R ariamist.office --output-on-failure` for the offline Office tool and permission checks. In Files, create a DOCX, XLSX and PPTX, edit and save each, then reopen it. Test saving a copy and changing the original externally while the editor is open. A stale save must leave both the editor and the external changes intact.

### Builds and deployment

See the [platform matrix and recovery guide](release-matrix.md) for build results, platform limits and installation steps. CMake writes `ariamist-build.txt` and `ariamist-dependencies.txt` to the build directory. Keep both reports and the applicable patches with each artifact. CI requires named C++23 modules for all six platforms and rejects mismatches in the CMake reports. The UI still uses HuxerUI code generation. Local toolchains without a supported scanner use the header path.

For Android, install SDK Platform 36 for the app and SDK Platform 37.0 (`platforms;android-37.0`) for Lib-LocalNetwork. Run `huxerui build android --abi x86_64,arm64-v8a --config release`. CMake records the resolved framework checkout and revision alongside the generated library graph in `.huxerui/generated/ariamist-framework.txt`. Gradle uses that checkout for both the Java view and the C++ JNI bindings. This keeps their method signatures in sync even with an older installed SDK.

Deploy the Web archive as one unit over HTTPS or loopback HTTP. Open `ariamist.html`. Serve the Wasm file with `application/wasm`. The origin must provide IndexedDB and Web Locks. One tab at a time owns the profile. Reload after closing another tab. Changing origin or clearing site storage loses access to the previous profile. Full-profile saves require free browser quota and can be expensive for long histories. If a save fails, copy your unsent text, free space without clearing this site’s data, then reload before trying again. Use models and HTTP MCP servers with compatible CORS policies. Never ship provider keys in the deployment directory.

HuxerUI's tested Web transport rejects manual redirects before sending a request. The [Web compatibility patch](../cmake/huxerui-web-redirect.patch) makes Fetch reject the redirect itself, preserving the MCP restriction. It only applies to the known transport implementation in the managed build tree.

### Desktop diagnostics and paginated chats

Office on macOS with Homebrew LLVM and LocalNetwork on iOS use Apple's `/usr/bin/libtool -static` to create Darwin archives for their C dependencies. This keeps the archive index readable by the Apple linker and the iOS archive merger even when the optional Everest objects export no symbols.

The Linux [Wayland picker patch](../cmake/huxerui-wayland-picker.patch) exports the GTK toplevel on map and releases it on unmap. The portal uses the exported parent handle, falling back to an unparented dialog if unsupported. X11 keeps its window ID. After building tests, run `python3 tests/wayland_picker.py <build-dir>/ariamist_tests` for the optional isolated KWin and mock FileChooser test. It requires KWin, PyGObject and dbus-run-session.

The [composition report patch](../cmake/huxerui-composition-report.patch) lets the desktop app format a composition error before the platform reports it and add controls to the fallback page. The [task exception patch](../cmake/huxerui-task-exception.patch) keeps the original uncaught exception available to the terminate handler. Both patches apply only to build-managed desktop HuxerUI sources.

The Linux notification test uses a private session bus and a mock desktop notification service. It skips when `dbus-run-session` or Python GObject bindings are unavailable. Android creates the task notification channel at launch. Windows uses separate HuxerUI toast identities for development and release builds.

The [composer patch](../cmake/agentkit-composer-line-height.patch) uses a shared line height for placeholder and draft text and a common CJK and Latin font on Windows. The [composer layout patch](../cmake/agentkit-composer-layout.patch) extends the native editor scrollbar to the right edge above the toolbar and aligns the send, stop and context controls with the app’s 32 DIP buttons. The [editor decoration patch](../cmake/agentkit-editor-decoration.patch) lets the app paint inline suggestions using the editor’s text style, gutter and focus state.

The [earlier history patch](../cmake/agentkit-earlier-history.patch) keeps row padding on a layout node when the first virtual item loads older messages. To exercise the regression, run `ctest --test-dir build -R ariamist.rewind --output-on-failure`. The [in-place rewind patch](../cmake/agentkit-rewind.patch) trims the transcript of an idle session and clears its compaction summary without changing the session ID or deleting execution receipts. When using `ARIAMIST_AGENTKIT_PATH`, the local checkout must also provide `Conversation::RewindAsync`. The test rewinds both the first and a later message, resends, reopens the same session, requests earlier history, and verifies one-time recovery and local reports. A fork can start at a high event sequence because it inherits prior history.

## Offline tests

The tests run without external models or real credentials. All desktop jobs check directory access, version conflicts and authorization expiry. The Ubuntu job requires modules. Test both the module and header configurations locally on Fedora. The signed updater test uses the OpenSSL 3 command line with an ephemeral signing key and a disposable installation. Linux protocol, workspace, MCP and updater tests use native GTK networking with local loopback servers. They share a private virtual display across each scenario’s subprocesses. Plain CTest uses `xvfb-run` with `xauth` or falls back to `gtk4-broadwayd` over private Unix sockets. If neither is installed, these cases skip with code 77. CI supplies a single Xvfb display for the full suite. Set `ARIAMIST_TEST_USE_DISPLAY=1` only to reuse a dedicated display or deliberately watch test windows on your desktop.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DARIAMIST_BUILD_TESTS=ON -DARIAMIST_USE_MODULES=ON
cmake --build build --target ariamist ariamist_tests
ctest --test-dir build --output-on-failure --no-tests=error
```

To repeat the Linux handoff test with a locally built AppImage, run `python3 tests/signed_updates.py build/ariamist_tests 0.1.0 path/to/ariamist.AppImage`. The updater replaces a temporary file and exercises rollback. This default test never executes the downloaded file.

To exercise automatic restart, append `--relaunch` only for a trusted local Ariamist AppImage of the same version built with a verification public key. Use an empty, dedicated Xvfb display, a private D-Bus session and Python Xlib. The test signs its loopback feed with a disposable key and checks the staged digest against the selected file before launching it. The new app must restore the test profile and acknowledge the update. The test closes the window and checks the session ID, two Echo replies and language preference.

To exercise a deployed Web archive, install Playwright and its Chromium browser in a separate tools directory, set `NODE_PATH` to that directory’s `node_modules` and run `node tests/browser.cjs path/to/extracted-bundle`. To exercise an upgrade, pass two extracted bundles with distinct Wasm binaries in order, as in `node tests/browser.cjs previous/ candidate/`. The test keeps the same origin, switches to the candidate, rolls back, then redeploys the candidate and checks the saved Echo replies after each switch.

For Android, install JDK 17, SDK Build Tools 35.0.0, the SDK emulator and the API 35 default x86_64 AOSP image. Set `ANDROID_HOME`, then run `python3 .github/scripts/smoke-android.py path/to/app-release-unsigned.apk path/to/evidence`. The test signs a temporary copy and creates a disposable Pixel 5 on port 5584. It checks the emulator identity before using the AOSP image's privileged ADB mode to inspect only the synthetic Echo database. The test waits for the app window and message editor before opening the keyboard. During startup it can select **Wait** on the Pixel launcher’s Quickstep timeout dialog. Ariamist failure dialogs still fail the test. It saves the disposable emulator screenshot and UI tree on failure. The app stays non-debuggable. The keystore, signed copy and database are temporary.

## Continuous integration

[Platform builds](../.github/workflows/linux.yml) runs six Release jobs. Changes limited to Markdown or the project site skip application builds. Keep Debug and the Fedora GCC module checks local. The macOS and iOS jobs select Homebrew LLVM for the C++ core and use the Apple SDK for native integration. For local macOS module builds, set `CXX` to the Homebrew LLVM `clang++` executable before configuring with Ninja. For local iOS module builds, set `ARIAMIST_LLVM_BIN` and `ARIAMIST_NINJA` in the ignored `platform/ios/Config/Local.xcconfig` to the LLVM bin directory and the Ninja executable respectively. Use a clean build directory when changing compilers.

| Runner | Work |
| --- | --- |
| Ubuntu 24.04 · Linux | Build once with Clang 20, libc++, clang-scan-deps and Ninja. Run CTest, create deb and RPM from the same installation tree, inspect both and run each extracted app twice on Ubuntu. |
| Windows 2022 | Build MSVC modules, run shared tests and check WiX installation, maximize-button hit testing, repair and restart. |
| macOS 26 | Build the app and DMG, run shared tests and check startup from a copied app bundle. |
| Ubuntu 24.04 · Web | Build Wasm, extract the deployment archive and exercise Chromium storage, Echo and MCP. |
| Ubuntu 24.04 · Android | Try Google’s Maven Central mirror before Central on GitHub-hosted runners to reduce rate limiting. Build an unsigned APK for arm64-v8a and x86_64, then check Echo and process recovery on the emulator. |
| macOS 26 · iOS | Package the arm64 simulator app, install it and compare the stored session before and after relaunch. |

### Publishing a tag

For a version tag such as `v0.1.12`, the [per-platform workflow](../.github/workflows/platform.yml) publishes each platform immediately after its own checks pass. Build jobs have read access and archive diagnostic files even on failure. A separate upload job downloads only its validated artifact, checks that the tag matches the project version and the checked-out commit, and uploads only that platform's packages. The first publisher creates the release if needed. Existing release notes are preserved.

Starting with 0.1.18, public packages use `ariamist-<version>-<platform>-<architecture>.<extension>`. The upload job uses the target build report for desktop and Web packages and the verified ABI of each split APK for Android. Only unsigned APKs add `-unsigned` before the extension.

| Platform | Architecture | Extensions |
| --- | --- | --- |
| Windows | `x86_64` | `.exe` |
| macOS | `arm64` | `.dmg` |
| Linux | `x86_64` | `.deb`, `.rpm` |
| Android | `arm64`, `x86_64` | `.apk` |
| Web | `wasm32` | `.tar.gz` |

After the platform jobs finish, a separate job reads the SHA-256 digests of the uploaded packages on the matching GitHub release and publishes one `SHA256SUMS` file. It includes successful platforms even if another build fails. Retrying one platform refreshes the list for the whole release. Download the list alongside the packages and run `sha256sum --check --ignore-missing SHA256SUMS` in that directory. For packages installed via APT or DNF, use the package manager's repository verification.

The iOS simulator archive stays in Actions. To retry just one platform, select it in **Run workflow** and specify `release_tag` with a ref that points at that tag's commit. For example, run `gh workflow run linux.yml --ref v0.1.12 -f platform=macos -f release_tag=v0.1.12`. Run `python3 tests/stage_release.py` to check package selection locally.

## Project site

The bilingual [Astro site](../site/) deploys separately through [GitHub Pages](../.github/workflows/pages.yml). From `site/`, use Node.js 24 and run `npm ci`, `npm run build` and `npm run preview`. Open `/ariamist/` and `/ariamist/en.html` on the preview server. Both pages share one template and a system, light or dark appearance preference. Only the static output in `site/dist/` is published. Keep provider configuration outside the site.

### Linux package repositories

All platforms display **Ariamist**. Windows uses the same name for the installer publisher, the executable's product metadata and shortcuts. APT and DNF use the package name `ariamist`. The Linux command `/usr/bin/ariamist` links to `/usr/lib/ariamist/bin/ariamist` from 0.1.16 onward. The internal ID `org.ariamist.app` remains stable for desktop integration, notifications, app data and updates.

Remove any old `org.ariamist.app` package before installing `ariamist` because both packages own the same application files.

The DEB and RPM include [install.sh](../site/public/install.sh) and the public key in `/usr/share/ariamist`. On first install, the package hook uses the local key, verifies its pinned digest and adds the corresponding repository without downloading anything or invoking a package manager. The standalone script refreshes the Ariamist index and installs the package with APT or DNF. The installation step uses all enabled distribution repositories for dependencies. A failed refresh stops the installation. Both paths preserve custom sources and refuse to overwrite an unexpected key. DNF may prompt to trust the referenced key on first use. Upgrades respect deleted sources. Removing the app leaves the repository configured. Run `python3 site/scripts/test-install.py` to test both paths offline.

On Fedora, the standalone installer forces a refresh of the Ariamist repository even when DNF considers its cache current. The repository serves only the latest RPM. If an older index points to a missing RPM or hides an upgrade, run `sudo dnf --refresh --repo=ariamist makecache`, then `sudo dnf upgrade ariamist` (or `sudo dnf install ariamist` after removal).

The Linux packages recommend a graphical askpass helper for direct sudo commands. Fedora uses `openssh-askpass` and Ubuntu uses `ssh-askpass-gnome` or another `ssh-askpass` provider. See [desktop command usage](usage.md#desktop-folder-chats) for authentication behavior.

The RPM requires Fedora's system providers for libc++ and OpenSSL 3 when the binaries link to them. Other applications can advertise the same library names from private directories outside the loader's search path. On Fedora 45, repair an older installation missing these libraries with `sudo dnf install openssl3-libs libcxx libcxxabi`.

As soon as both Linux packages upload successfully, the Linux publisher sends an `ariamist-linux-published` repository dispatch. This also runs on a Linux republish. Pages runs on `main` and selects the newest stable release with both packages independently of the other platform builds. Retrying an older release cannot select it over a newer complete release. Run **Project site** on `main` to refresh after replacing assets manually. [Collection](../site/scripts/fetch-packages.sh) checks the GitHub SHA-256 digests, package IDs, architectures and versions. Pages passes the verified version to Astro as `ARIAMIST_LINUX_VERSION` to link directly to the hosted DEB and signed RPM. A failed deployment leaves the previous site in place.

[Signing](../site/scripts/sign-repositories.sh) uses the dedicated OpenPGP private key in the `github-pages` environment secret `LINUX_REPOSITORY_SIGNING_KEY`. Only the public key belongs in [site/public/ariamist.asc](../site/public/ariamist.asc). The fingerprint is `B5EE 0BFC F016 868B 0D4D 3632 4CB7 33CB 19CF EFB5`. Keep a private backup and revocation certificate outside the checkout. For rotation, update the public key, its pinned SHA-256 in [install.sh](../site/public/install.sh), the secret and this fingerprint together. Existing clients must install the replacement key.

APT verifies the signed stable index under `/ariamist/apt`. DNF verifies both metadata and RPM signatures under `/ariamist/rpm`. The signed RPM on Pages differs from the unmodified GitHub release download. To remove the repository, delete only the Ariamist source and key files configured by the script (`/etc/apt/sources.list.d/ariamist.list` and `/etc/apt/keyrings/ariamist.asc`, or `/etc/yum.repos.d/ariamist.repo` and `/etc/pki/rpm-gpg/RPM-GPG-KEY-ariamist`). This leaves the installed app and user data intact.

## Project Layout

- `CMakeLists.txt` / `HuxerUIProject.cmake` — CMake app configuration and HuxerUI integration.
- `src/application.cpp` — Application and desktop window configuration.
- `src/app.cpp` and `src/ui/` — Themed `AgentChat` workspace, custom title bar and tray.
- `tests/` — Offline lifecycle, model and UI tests.
- `src/agent/` — The `ariamist.agent` module exposes runtime setup, model registration, and conversation creation.
- `src/config/` — The `ariamist.config` module creates model adapters and integrates the OS vault.
- `src/updates/` — Desktop release checks, signature policy and installation handoff in `ariamist.updates`.
- `tools/release/` — The `ariamist.release` module prepares and verifies signed desktop update manifests.
- `src/workspace/` — The `ariamist.workspace` module checks folder permissions and registers file and command tools. Desktop search and skill discovery share `src/workspace/desktop.cpp`. Linux and macOS share descriptor-based operations in `src/workspace/posix.cpp`. OS-specific adapters live under `platform/<os>/`.
- `src/mcp/` — The `ariamist.mcp` module connects AgentKit to HTTP and the Linux stdio adapter in `platform/linux/mcp.cpp`.
- `src/storage/` — The `ariamist.storage` module migrates host tables and supplies the AgentKit session store.
- `platform/` — Platform shells for `windows`, `macos`, `linux`, `web`, `android`, and `ios`.
- `resources/` — Bundled application resources (namespace `app`).
- `.agents/skills/` — HuxerUI skill installed by `huxerui create`.

## Framework and community libraries

Desktop builds resolve Lib-Archive before Office and PluginKit so both reuse the same target and revision.

The Windows installer uses the application's DPI manifest and HuxerUI's `WindowTitleBar` with platform caption controls. On Windows 11, open the setup UI, drag its title bar between displays with different scaling, double-click to maximize and restore, and hover over the maximize button to check Snap Layouts. Check the stage label and action buttons at the minimum window size in light and dark mode.

The Windows setup bundle uses [HuxerUI #259](https://github.com/HuxerUI/HuxerUI/pull/259) to check for running copies of `ariamist.exe` under registered MSI installation directories. Refresh older offline build trees before packaging. The MSI records `ARPINSTALLLOCATION` and the bundle uses the same MSI upgrade code to find it. Only the bundle disables MSI Restart Manager. Quiet and passive setup request a normal exit and fail with error 32 if the process remains open. Ariamist handles the installer’s direct `WM_CLOSE` through normal shutdown even when close-to-tray is enabled. The caption button and `SC_CLOSE` (Alt+F4) still follow the user’s tray preference. The Windows smoke test starts a quiet repair with the app running and checks for a clean exit and session recovery.

Every online CMake configuration resolves the latest default branch of HuxerUI, [Lib-Media](https://github.com/HuxerUI/Lib-Media), [Lib-AlphaVideo](https://github.com/HuxerUI/Lib-AlphaVideo), [Lib-Charts](https://github.com/HuxerUI/Lib-Charts), Lib-Markdown, Lib-RichEditor, Lib-AgentKit and, on native targets, Lib-SQLite, Lib-SecureStorage, [Lib-LocalNetwork](https://github.com/HuxerUI/Lib-LocalNetwork) and [Lib-QRCode](https://github.com/HuxerUI/Lib-QRCode). Android and iOS also use [Lib-Camera](https://github.com/HuxerUI/Lib-Camera) and its [Lib-AudioCapture](https://github.com/HuxerUI/Lib-AudioCapture) dependency for the pairing scanner. Desktop builds also resolve Lib-Archive and [Lib-DesktopUpdater](https://github.com/HuxerUI/Lib-DesktopUpdater). [Dependencies.cmake](../cmake/Dependencies.cmake) resolves each HEAD to a full commit for that build. The framework builds from source. The libraries use `huxerui_use_library` with HTTPS URLs. Registering Media before AlphaVideo selects the same player for both. On Android, AlphaVideo ships native C++ sources compiled by CMake without a separate Gradle module. Registering Markdown and RichEditor first keeps AgentKit from selecting older revisions.

Check `ariamist-dependencies.txt` in the build directory for resolved commits and compatibility patches. A failed refresh emits a warning and reuses the cached commit if available. To work offline after a successful online build, configure the same directory with `-DARIAMIST_OFFLINE=ON`. Set it back to `OFF` to resume updates.

The [history compaction patch](../cmake/agentkit-local-compaction.patch) extends the [manual compaction API](../cmake/agentkit-context-compaction.patch) with a runtime policy for automatic and manual summaries. Ariamist supplies the local extractor and uses AgentKit’s token estimator. Run `ctest --test-dir build -R ariamist.commands --output-on-failure` to exercise all three modes with an offline provider.

CMake applies compatibility patches to the fetched AgentKit copy in the build directory and skips any patch whose changes are already present upstream. [Huxer Design compatibility](../cmake/agentkit-huxer-design.patch) updates the button and text field style APIs on older checkouts; current AgentKit HEAD already includes this migration. [Retry handling](../cmake/agentkit-retry.patch) reuses the original user message when the latest attempt failed before producing any output. Earlier attempts remain visible. [Optional catalogs](../cmake/agentkit-optional-catalog.patch) skips catalog discovery for text-only models while retaining explicit tool requirements, static tool and delegation checks. [Chat media](../cmake/agentkit-chat-media.patch) lets the host decorate selectable paragraphs and preview draft images in the main chat. [Side chat attachments](../cmake/agentkit-side-attachments.patch) adds an isolated composer hook for opened ephemeral sessions and keeps selections for different assistants separate. [Reasoning effort](../cmake/agentkit-reasoning-effort.patch) adds `reasoning_effort` to the five public model option structs, and encodes it in each protocol's request body. The [custom effort patch](../cmake/agentkit-custom-effort.patch) permits bounded symbolic levels and preserves custom names when uppercasing Gemini requests. [Composer hooks](../cmake/agentkit-composer-hooks.patch) renders host controls above the composer bubble and before the send control, and lets the host consume submitted slash commands. [Context compaction](../cmake/agentkit-context-compaction.patch) adds `Conversation::CompactAsync` and applies the cached summary to later model turns. On GCC 14, a [compiler compatibility patch](../cmake/agentkit-gcc14-headers.patch) names the request header vectors before suspending HTTP coroutines to avoid a compiler crash. A local `-DARIAMIST_AGENTKIT_PATH=/path/to/Lib-AgentKit` override must already support the framework, retries, optional catalogs, the [side chat model binding](../cmake/agentkit-side-model.patch), the side chat composer hook, the chat media renderer, the composer hooks, context compaction, `reasoning_effort` [provider output limits](../cmake/agentkit-output-tokens.patch) and [queued input reordering](../cmake/agentkit-queue-reorder.patch). Local checkouts are never patched.

The [context meter patch](../cmake/agentkit-context-meter.patch) tracks input estimates when a model has no declared limit. The [visibility patch](../cmake/agentkit-context-visibility.patch) adds `AgentChatLayoutStyle::show_context_usage` for the main and side chat composers. A local AgentKit override needs both changes.

When RichEditor builds SweetLine on Apple platforms, CMake includes `<locale>` for its C++ sources so libc++ declares `std::wstring_convert`. With MSVC, CMake detects SweetLine’s generated raw JSON strings and splits them into adjacent literals in a build-local include. The original syntax data and upstream checkout remain unchanged.

For Apple targets, SecureStorage needs `__STDC_WANT_LIB_EXT1__` before the first system header for `memset_s`. CMake applies this definition only to that library.

The [Windows WebView host patch](../cmake/webview-windows-host.patch) stores WebView2 data in `%LOCALAPPDATA%\Ariamist\WebView2` so installations under Program Files can start the browser. It clears the child window during startup and starts WebView2 after the event handler is connected. For a Windows smoke test, launch the installed app as a standard user, open **Browser** from the right sidebar, load a page, switch tabs and reload. Maximize and restore on each display and check that the taskbar remains accessible.

In **Browser**, navigate to an unused localhost port. The error banner should stay visible without repeated navigation or flicker. Reload once, then open a working address. The banner should clear and the page should load in the same tab.

The Windows installer smoke test sends [WM_NCHITTEST to the maximize button](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/ui/apply-snap-layout-menu) and expects `HTMAXBUTTON`. To check the flyout itself, use Windows 11 with Snap Layouts enabled. Hover over the maximize or restore button with the sidebar closed and again with Browser open. Check that the layout picker appears and that selecting a zone places the window there.

The [macOS](../cmake/webview-macos-cookie-keys.patch) and [iOS](../cmake/webview-ios-cookie-keys.patch) WebView patches use string values for `HttpOnly` and `SameSite=None` where Foundation lacks the corresponding constants.

When generating the library graph, Ariamist [moves the legacy LocalNetwork Swift package](../cmake/localnetwork-ios-package.patch) into `platform/ios/LocalNetwork/` in the fetched copy. The iOS CLI looks for a directory matching the product name. The patch is skipped once upstream adopts this layout.

On iOS, LocalNetwork bundles Mbed TLS in its own static archive. When that bundling step is present, Ariamist keeps the TLS headers and compile definitions but omits the redundant TLS link entries from HuxerUI’s combined archive. This prevents duplicate symbols when Xcode loads the entire archive.

On macOS, upstream Clang diagnoses CoreFoundation's `CF_ENUM` typedefs as invalid C++. The directory adapter scopes an exception to the SDK include. DesktopUpdater treats the same diagnostic as a warning in its private C++ build.

On iOS the app links the SDK's zlib explicitly. This places `-lz` in HuxerUI's generated `link.rsp` so Xcode can resolve the libgit2 compression functions in the combined archive.

When upstream Clang 23 or newer compiles Objective-C++ for Apple platforms, [HuxerUIProject.cmake](../HuxerUIProject.cmake) disables class-selector stubs. This keeps the `.mm` bindings compatible with Xcode linkers that cannot resolve `objc_msgSendClass$` symbols. AppleClang and the C++ module scanner are unchanged.

For Web, the static core and importing app use the same Emscripten PIC default. Enabling PIC only on the core changes Wasm target features such as `mutable-globals` and makes its compiled modules incompatible with the app.

The [span compatibility patch](../cmake/agentkit-span-background.patch) only applies when Lib-Markdown supports inline code backgrounds and AgentKit still uses its legacy painter. AgentKit builds targeting HuxerUI 0.9.6 and later already use native text spans.

The [composer surface patch](../cmake/agentkit-composer-surface.patch) uses the theme's raised surface and focus colors. The [composer radius patch](../cmake/agentkit-composer-radius.patch) rounds the two composer styles to 20 and 18 DIPs. The [follow-up patch](../cmake/agentkit-queue-steer.patch) reads the send mode from settings and retains per-message queue actions.

The [tool failure patch](../cmake/agentkit-tool-failure.patch) localizes stream parsing and retry notices. It preserves AgentKit’s retry restrictions and distinguishes a completed tool call from an unknown outcome.

The [follow latest patch](../cmake/agentkit-follow-latest.patch) detects new user messages in the flat transcript and resumes scrolling to the latest row after sending. The [precision scroll patch](../cmake/agentkit-precision-scroll.patch) pauses automatic following as soon as a manual scroll leaves the bottom. The offline `ariamist.echo` test checks small touchpad steps across frames, scrolling back down and sending after scrolling up.

The [chat timeline patch](../cmake/agentkit-timeline.patch) adds a centered feedback row at the end of the virtualized transcript. It exposes an optional host feedback callback and passes custom block renderers through read-only message views. Desktop shell details use that renderer to show live logs and saved receipts.

The [reply actions patch](../cmake/agentkit-no-regenerate.patch) removes regeneration from chat controls and callbacks. It keeps the status, elapsed time and change summary. Local AgentKit overrides must provide the same behavior.

The [host delegation patch](../cmake/agentkit-host-delegation.patch) exposes AgentKit's built-in delegation tool to explicitly opted-in hosted completions, pins the child to the parent model revision and projects task text into the owning user's snapshot. The [host input patch](../cmake/agentkit-host-input.patch) keeps empty host instructions out of model requests. A local AgentKit override must provide these interfaces and behaviors too. The offline `ariamist.presets` test exercises ordinary delegation and reopens the task history through the UI.
