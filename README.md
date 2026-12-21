# Ariamist

Cross-platform C++23 AI agent application built with [HuxerUI](https://github.com/HuxerUI/HuxerUI) and [`HuxerUI/Lib-AgentKit`](https://github.com/HuxerUI/Lib-AgentKit).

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

Every online CMake configuration resolves the latest default branch of HuxerUI, Lib-Markdown, Lib-RichEditor, Lib-AgentKit and, on native targets, Lib-SQLite and Lib-SecureStorage. Desktop builds also resolve Lib-Archive and [Lib-DesktopUpdater](https://github.com/HuxerUI/Lib-DesktopUpdater). [Dependencies.cmake](cmake/Dependencies.cmake) resolves each HEAD to a full commit for that build. The framework builds from source. The libraries use `huxerui_use_library` with HTTPS URLs. Registering Markdown and RichEditor first keeps AgentKit from selecting older revisions.

Check `ariamist-dependencies.txt` in the build directory for resolved commits and compatibility patches. A failed refresh emits a warning and reuses the cached commit if available. To work offline after a successful online build, configure the same directory with `-DARIAMIST_OFFLINE=ON`. Set it back to `OFF` to resume updates.

For AgentKit df67ebf only, CMake applies four common patches to the fetched copy in the build directory. [Huxer Design compatibility](cmake/agentkit-huxer-design.patch) updates the button and text field style APIs. [Retry handling](cmake/agentkit-retry.patch) reuses the original user message when the latest attempt failed before producing any output. Earlier attempts remain visible. [Optional catalogs](cmake/agentkit-optional-catalog.patch) skips catalog discovery for text-only models while retaining explicit tool requirements, static tool and delegation checks. [Side chat attachments](cmake/agentkit-side-attachments.patch) adds an isolated composer hook for opened ephemeral sessions and keeps selections for different assistants separate. On GCC 14, a [compiler compatibility patch](cmake/agentkit-gcc14-headers.patch) names the request header vectors before suspending HTTP coroutines to avoid a compiler crash. A local `-DARIAMIST_AGENTKIT_PATH=/path/to/Lib-AgentKit` override must already support the framework, retries, optional catalogs and the side chat composer hook. Local checkouts are never patched.

## Prerequisites

- Git, network access for the first build and the `huxerui` CLI on `PATH` (CLI 0.8.0 tested).
- CMake 3.20+ and a compiler supporting C++23 or later. For named modules on Linux, use CMake 3.28+, Ninja 1.11+, and GCC 15+ or Clang 16+ with `clang-scan-deps`.
- For Linux, install GTK 4, GLib 2 with GIO, libepoxy, libsoup 3 and libsecret development packages. The [platform workflow](.github/workflows/linux.yml) lists the Ubuntu packages. The Linux test suite also uses Python 3 with SQLite and the OpenSSL 3 CLI for temporary test signatures.
- Linux packaging requires patchelf 0.19.0+ and binutils. Install `file` and `dpkg-dev` for deb or `rpm-build` for RPM.
- Check host readiness with `huxerui doctor <platform>`.

Supported toolchains enable named modules by default. GCC 14.2 rejects shared declarations across the module interfaces, so GCC 14 defaults to the C++23 header path. GCC 16.2 is the tested module compiler. The UI stays in a regular `.cpp` file and imports `ariamist.agent`. Configure CMake with `-DARIAMIST_USE_MODULES=OFF` to use the same API through its header when module scanning is unavailable. Both paths require C++23.

## Build and Run

```bash
huxerui build linux
huxerui run linux
```

Replace `linux` with `windows`, `macos`, `web`, `android`, or `ios` on supported hosts.

The workspace uses Huxer Design and follows the system light/dark setting. On desktops, minimize hides the window when a system tray is available. Activate the tray icon to restore it. The tray menu can also start a chat or quit. Closing the window drains the runtime and exits. Without a tray, minimize uses the native window manager.

### Builds and deployment

See the [platform matrix and recovery guide](docs/release-matrix.md) for build results, platform limits and installation steps. CMake writes `ariamist-build.txt` and `ariamist-dependencies.txt` to the build directory. Keep both reports and the applicable patches with each artifact. Android and iOS use the same C++23 implementations with module scanning disabled.

Deploy the Web archive as one unit over HTTPS or loopback HTTP. Open `ariamist.html`. Serve the Wasm file with `application/wasm`. The origin must provide IndexedDB and Web Locks. One tab at a time owns the profile. Reload after closing another tab. Changing origin or clearing site storage loses access to the previous profile. Full-profile saves require free browser quota and can be expensive for long histories. If a save fails, copy your unsent text, free space without clearing this site’s data, then reload before trying again. Use models and HTTP MCP servers with compatible CORS policies. Never ship provider keys in the deployment directory.

HuxerUI's tested Web transport rejects manual redirects before sending a request. The [Web compatibility patch](cmake/huxerui-web-redirect.patch) makes Fetch reject the redirect itself, preserving the MCP restriction. It only applies to the known transport implementation in the managed build tree.

## Desktop updates

On Linux, Windows and macOS, open **Settings → Check for updates**. The displayed version comes from CMake’s project version. A manual check queries the public stable releases of [ariamist/ariamist](https://github.com/ariamist/ariamist/releases) without model credentials. No check runs in the background. A missing release or compatible package is reported as no newer compatible version. A denied or rate-limited request can be retried later.

Default builds only check release metadata. For a distribution build, set `-DARIAMIST_UPDATE_PUBLIC_KEY=<base64-public-key>` to the Base64 encoding of the raw 32-byte Ed25519 **public** key. Keep the private signing key outside this project. Attach `update-manifest.json` and the matching desktop packages to a stable GitHub release. Follow the [updater manifest and signing format](https://github.com/HuxerUI/Lib-DesktopUpdater#update-manifest-and-signing). Use HTTPS GitHub release asset URLs, declare the package size and SHA-256 digest, and sign each asset for its exact version, platform, architecture and format.

With a verification key and a supported self-managed installation, select **Download update** and wait for verification. **Install and restart** requires confirmation. Finish active and queued work first and save drafts. After handoff, Ariamist closes AgentKit and the profile through the normal window close path. A successful startup into the expected version confirms update health. For package-manager installations, use the original installation channel. Web, Android and iOS builds omit the desktop updater.

### Preparing a desktop release

Set `ARIAMIST_UPDATE_PUBLIC_KEY` when configuring **each desktop Release build**. Use the same Base64 public key for every target. The build report records the SHA-256 digest of the Base64 text. Default builds have an empty digest and cannot be prepared as update candidates.

Build the offline release tool with `cmake --build build --target ariamist_release`. The tool accepts one or more pairs of a package and its corresponding `ariamist-build.txt`. Use the final OS-signed files after Windows signing or macOS notarization. Keep the matching dependency reports and test results for the release record.

```bash
build/ariamist_release prepare candidate \
  dist/linux/ariamist-0.1.0.AppImage linux-build/ariamist-build.txt \
  dist/windows/ariamist-Setup-0.1.0.exe windows-build/ariamist-build.txt \
  dist/macos/ariamist-0.1.0.dmg macos-build/ariamist-build.txt
```

Choose a new output directory. The tool creates it and refuses to reuse an existing directory. For each `candidate/<platform>-<arch>.payload`, have the external signer sign the exact file bytes using Ed25519. Put the standard single-line Base64 signature in the matching `.sig` file, for example `candidate/linux-x64.sig`. Keep private keys out of the build and staging directories. Then run

```bash
build/ariamist_release finalize candidate "$ARIAMIST_UPDATE_PUBLIC_KEY"
```

The tool recomputes package hashes, checks the build reports and verifies each detached signature through Lib-DesktopUpdater. It writes `candidate/packages/update-manifest.json` only after every target passes. Upload just the contents of `candidate/packages/` to the matching `v<version>` stable release without changing filenames. The tool trusts the supplied build reports for version and CPU architecture. Run native installation and signature checks separately. Nothing is uploaded by either command.

## Sessions and settings

Use **Sidebar** to show or hide the chat list. Select a chat to switch. The row menu provides rename, archive, unarchive and delete actions. Deletion requires confirmation. Drafts stay in memory while you switch between chats.

In a native build, select text in a message and choose **Quote** or **Side chat**. Side chats use a separate assistant without tools and follow the session model, ignoring one-off overrides. Their messages stay out of the sidebar and disappear on restart. AgentKit registers assistants at startup, so text selection actions for a newly added model require one restart. Normal chat works immediately.

Native builds use `ariamist.sqlite3` in the application data directory. AgentKit owns its session records. The host stores model versions, credential references, the last session, model preferences and appearance separately. An existing version-zero database is backed up before migration. Startup errors expose **Retry** and never silently create a replacement history. Web uses a browser-local profile in IndexedDB and retains API keys only in page memory. Re-enter the key after reloading. Keep sensitive text out of prompts, filenames and endpoint URLs.

**Settings** saves the theme, language (system, English or Chinese) and global model. **Next** on the composer changes the session preference. Choose **Use once** to override it for the next accepted message or queue item. The active run keeps its original model and version.

Choose **Add model** and enter the protocol, base URL, model name and API key. **Test connection** sends a short `Reply with OK.` prompt to the configured endpoint without chat history. A provider can charge for this request. The adapters cover Chat Completions (OpenAI, DeepSeek, GLM, Gemini and generic compatible), Anthropic Messages, OpenAI Responses, Gemini GenerateContent and Gemini Interactions.

Use **…** to edit or disable a saved model. Edits publish new revisions. To delete a model and its credentials, switch the global and session defaults away from it, finish or cancel outstanding work, disable the model and confirm deletion. This removes all revisions, including those needed to retry old requests.

The OS vault stores API keys on supported systems. If saving fails, the app warns you and retains the key in memory until exit. After restarting, enter the key again on the chat screen. After an authentication failure, **Update key** applies to the failed revision for this process. Choose **Retry** explicitly to send the request again. On native targets, conversation text and endpoint metadata live in ordinary SQLite, so keep credentials out of prompts and URLs.

Ariamist shows recovery guidance in English or Chinese. A rate-limited model request may make two more attempts within the same run before publishing output. After an interrupted stream, check the partial answer before retrying. If a tool outcome is unknown, verify the original operation first.

## Agent presets

Open **Agents** in the sidebar on a native build. Set the name, instructions, default model, folder permissions, permitted delegates and per-task model and tool limits. Use a saved model with tool support for folder access or delegation. Restart to register new versions. Choose **Start chat**, or open a folder chat first and choose **Start in current folder** to create an independent conversation. Grant folder access separately in each chat. Select the agent name by the composer to inspect parent and child runs, approvals, usage and completion status.

Existing chats and delegate links keep their original preset version. The current model revision is resolved for new work. A model referenced by a preset cannot be deleted. Only one level of delegation is allowed, with up to two concurrent children. Delegates use the same model ID and a subset of the parent’s tools. Custom agents can read, search and optionally propose edits and reverts. They cannot use commands, skills or MCP. Folder permissions expire at exit. Reject pending edits from an earlier launch and request a fresh preview.

## Cross-chat collaboration

Create a recipient agent with **Allow text requests between chats** enabled. Create a second collaboration agent and select the recipient under **Allowed recipients**. Restart, start a chat with each role, then use **Collaboration** in the sending chat. Choose the destination chat, review the exact text and set a reply deadline of 1, 5 or 10 minutes. A quoted passage pre-fills the editable text. Sharing does not send history, files, attachments or tool permissions. A waiting request can be withdrawn before acceptance.

In the receiving chat, open **Collaboration** to check the source and deadline. **Accept** runs the recipient agent’s default model with the shared text and the recipient chat’s own history. Use **Review reply** to edit and confirm the response or decline. Only confirmed text returns to the original request. The sender can check the status and request ID under **Collaboration**. Both conversations and held requests use the local profile. Stopping the sender’s wait does not cancel independent work that the recipient already accepted.

## Desktop folder chats

Choose **New chat in folder** in the sidebar. Selecting a folder creates a separate chat and stores its location in the local profile. To share files, choose a saved Chat Completions model that supports function calls, select **Allow access**, then verify the model version, endpoint and directory. The connection test checks text streaming only. Echo, environment models, other protocols and side chats have no file tools.

Only grant access to folders without secrets. During a grant the model can request multiple files by relative path without further prompts. Each file must be regular UTF-8 text of at most 64 KiB. Hidden paths, symbolic links, files with multiple hard links and mount crossings are rejected. The adapters have different system requirements.

- Linux requires `openat2` and filesystem support for `statx` birth times.
- macOS checks each component from the selected directory using `openat` and refuses files with extended attributes, special flags or ACLs for editing.
- Windows uses local fixed drives and UTF-16 file APIs. Network shares, reparse points, device names, alternate data streams and trailing dots or spaces are unsupported. The directory ID includes its creation time. A filesystem that changes this value can require selecting the folder again.

Linux has been tested end to end. Native Windows and macOS verification is pending. Web and mobile builds do not register these tools.

The model can search for a case-sensitive literal of up to 256 bytes. Search returns the first matching line number per file and stops after 512 directory entries, two seconds of traversal or 8 KiB of matches.

The following operations require a separate approval each time. Review the target and proposed change or command. Use **Deny** to decline or the stop button to cancel a running turn.

- Replace a unique text fragment in an existing user-owned writable file. Each side of the change is limited to 4 KiB. **Draft rollback** inserts an editable request for the model. Send it and review the inverse change before approving. The original edit must belong to this conversation and the file must still match its recorded version.
- Create one private directory directly under the root with `mkdir`, or count newlines in a validated file snapshot with `wc_lines`. Linux runs fixed executables under `/usr/bin` without a shell, with a three-second timeout and at most 64 bytes of output. Windows and macOS create the directory and count newlines in process. Neither action starts a child process on those platforms.

If a file changes during review, use **Draft new request** to have the model read it again. Replacement checks the version and stages a file in the same directory. Linux and macOS use advisory locking and rename. Windows uses `ReplaceFileW` with metadata merging. Avoid concurrent writes during approval, since the last check and rename are separate operations. If a result is unknown after an interruption, inspect the target before requesting any other change.

Local SQLite stores tool history and receipts, including the edited fragments needed for rollback. Deleting a chat clears its host receipts. Deleting history cannot undo changes on disk.

**Revoke access** stops further access for this chat. Changing model versions, disabling the model, archiving the chat or exiting also clears the grant. **Forget folder** disconnects all associated chats. Neither action deletes history or retracts anything already transmitted. After moving a directory on the same filesystem, select it again to reconnect its chats. A replacement at the old location cannot inherit access.

## Reviewing edit versions

In an authorized folder chat, select a file card in the transcript and choose **Review**, or open **Versions** to browse approved edits, newest first. Each chat tracks its own versions per file. The review shows the exact changed fragment, with document views for Markdown, text and reStructuredText, report views for CSV, TSV and log files, and a code diff for other files. The review never reloads the entire file. **Source and approval** shows the original chat, Run, tool call, approval, plan and file versions.

For the latest version, **Propose revision** replaces the approved fragment and **Propose rollback** reverses it. These actions use a local approval plan without calling the model. Review the exact replacement in chat. Approval requires a live grant and an unchanged file. A successful operation publishes a new version and leaves earlier links intact. Reauthorize after restarting to open those links. If the app exits after writing the file but before publishing the version, recovery can verify a recorded effect without creating a new review card.

## Image attachments

When saving a Chat Completions, Gemini GenerateContent or Gemini Interactions model, enable **Model accepts images** only if the specific endpoint accepts vision requests. This setting is off by default and belongs to the saved model revision. The text-only connection probe cannot verify image support.

Use **Add image**, paste an image or drop PNG and JPEG files into the main composer. Each image must be at most 2 MiB and 16 megapixels. Each message accepts up to four images totaling at most 3 MiB. Other input and history count toward the model context budget. Review the thumbnails before sending. Switching to a text-only model keeps the draft until you remove the images or select a compatible model.

Draft images stay in memory. Submitting an image to a normal conversation stores its exact bytes in the local profile, including any embedded metadata. Click the image entry to preview it after restart. A normal follow-up does not automatically send the previous image again. Deleting the conversation removes the stored images. Side chats do not inherit images from the parent conversation. After the first side chat question you can paste or drop images into its separate composer when the session model accepts images and there is no one-off override. Side chat images live in memory until exit with a combined 16 MiB limit.

## Workspace skills

In a desktop folder chat, grant read access to the current model. Choose **Choose skill** in the composer and select a version from `skills/<name>/SKILL.md` under that folder. Only the selected instructions go to the model. It can request text from the selected package’s `references/*.md` and `references/*.txt` with AgentKit’s skill reader. Ariamist does not run scripts from a skill.

Changing the instructions or a reference invalidates the earlier version. Select the new version before sending again. Revoking folder access keeps the draft in the editor until you remove the skill or restore access. The desktop reader applies the existing folder restrictions and 64 KiB per-file limit, with up to 64 skill directories, 16 references per package and a 4 MiB discovery budget.

## MCP servers and tool access

Open **Settings → MCP servers** to list the tools advertised by a server. The test uses an isolated AgentKit catalog and closes it after discovery. Testing alone never saves the connection or grants access.

- **HTTP** accepts HTTPS endpoints, or HTTP on `127.0.0.1` and `localhost`. Omit embedded credentials, query strings and fragments. Enter the optional bearer token separately. Editing the address clears the token. The client requests JSON or an event stream and does not follow redirects.
- **stdio** is available on Linux. Enter the absolute path of a trusted program and one argument per line. Review the program and arguments before confirming. The server runs under your account with a minimal environment and `/` as its working directory. It is not sandboxed. Do not include secrets in the arguments.

To grant access, select a saved model that supports tools, test the connection, select individual tools and choose **Allow in this chat**. Verify the source, tool names and model revision. Approve or deny each request after reviewing the program or URL and the arguments. Tool descriptions cannot grant permissions. Local folder access is independent.

Enabled servers reconnect on startup, including automatic launch of authorized stdio programs. Addresses, arguments, tool names and model bindings are stored in the profile. Bearer tokens use the system keyring. If a token cannot be stored, the entire grant lasts only until exit. Refresh an existing grant to discover changes to its allowed tools. Disable a grant to withdraw its tools or delete it to remove the configuration and saved token. Changing the allowlist requires a new grant. Updating or disabling the model and archiving the chat disable grants. Switching to another model leaves the original grant unavailable to the new model.

AgentKit closes catalog registration at startup. Each launch reserves eight slots for new grants in addition to existing grants. Restart to add more. Startup discovery runs concurrently with a shared 1.5-second network deadline. Use **Reconnect** for an offline server. A changed or removed tool invalidates its previous approval. Linux tests cover restoration of pending approvals with unchanged descriptors.

The connection uses AgentKit's MCP revision (`2026-07-28` in the tested build) with per-request metadata. Each request has a ten-second deadline and a 1 MiB response limit. **Cancel test** stops the request. **Retry** starts a fresh discovery. The transport marks a disconnected in-flight tool call as unknown and never resends it automatically.

## Offline tests

The tests run without external models or real credentials. All desktop jobs check directory access, version conflicts and authorization expiry. The Linux jobs run both module configurations. The signed updater test uses the OpenSSL 3 command line with an ephemeral signing key and a disposable installation. The native protocol, workspace, MCP and update tests use temporary loopback servers and skip with code 77 when no display is available. On a headless Linux host, install Xvfb and xauth and prefix the CTest command with `xvfb-run -a`.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DARIAMIST_BUILD_TESTS=ON -DARIAMIST_USE_MODULES=ON
cmake --build build --target ariamist ariamist_tests
ctest --test-dir build --output-on-failure --no-tests=error
```

To repeat the Linux handoff test with a locally built AppImage, run `python3 tests/signed_updates.py build/ariamist_tests 0.1.0 path/to/ariamist.AppImage` with a display. The updater replaces a temporary file and exercises rollback. This default test never executes the downloaded file.

To exercise automatic restart, append `--relaunch` only for a trusted local Ariamist AppImage of the same version built with a verification public key. Use an empty, dedicated Xvfb display, a private D-Bus session and Python Xlib. The test signs its loopback feed with a disposable key and checks the staged digest against the selected file before launching it. The new app must restore the test profile and acknowledge the update. The test closes the window and checks the session ID, two Echo replies and language preference.

To exercise a deployed Web archive, install Playwright and its Chromium browser in a separate tools directory, set `NODE_PATH` to that directory’s `node_modules` and run `node tests/browser.cjs path/to/extracted-bundle`. To exercise an upgrade, pass two extracted bundles with distinct Wasm binaries in order, as in `node tests/browser.cjs previous/ candidate/`. The test keeps the same origin, switches to the candidate, rolls back, then redeploys the candidate and checks the saved Echo replies after each switch.

For Android, install the SDK emulator and the API 35 default x86_64 system image. Set `ANDROID_HOME`, then run `python3 .github/scripts/smoke-android.py path/to/x86_64-debug.apk path/to/evidence`. The script creates a temporary Pixel 5 on port 5584, checks the Echo session after background process reclamation, and saves a restart screenshot. Use a debug build so the test can inspect its own temporary profile.

## Model Configuration

By default, Ariamist starts with a local echo `ModelProvider` so you can verify the `AgentRuntime` and `AgentChat` UI without credentials.

You can also register an OpenAI-compatible Chat Completions endpoint from the environment. On an existing profile, select the new model from **Settings** or **Next** after launch. The environment key stays in the process.

```bash
export ARIAMIST_API_KEY="your-api-key"
export ARIAMIST_MODEL="gpt-4o-mini"
# Optional (defaults to https://api.openai.com/v1)
export ARIAMIST_BASE_URL="https://api.openai.com/v1"
huxerui run linux
```

On Linux, `ariamist_tests live-probe` runs the same short Chat Completions connection test with an explicit HTTPS endpoint and process-only credentials supplied through the three environment variables above. It is opt-in and excluded from CTest. It prints a chunk count or an error category. Keep credentials out of shell history and project files.
