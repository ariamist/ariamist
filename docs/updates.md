# Desktop updates

[Overview](../README.md) · [Build guide](build.md) · [Platform matrix](release-matrix.md)

On Linux, Windows and macOS, open **Settings → Check for updates**. The displayed version comes from CMake’s project version. A manual check queries the public stable releases of [ariamist/ariamist](https://github.com/ariamist/ariamist/releases) without model credentials. No check runs in the background. A missing release or compatible package is reported as no newer compatible version. A denied or rate-limited request can be retried later.

Default builds only check release metadata. For a distribution build, set `-DARIAMIST_UPDATE_PUBLIC_KEY=<base64-public-key>` to the Base64 encoding of the raw 32-byte Ed25519 **public** key. Keep the private signing key outside this project. Attach `update-manifest.json` and the matching desktop packages to a stable GitHub release. Follow the [updater manifest and signing format](https://github.com/HuxerUI/Lib-DesktopUpdater#update-manifest-and-signing). Use HTTPS GitHub release asset URLs, declare the package size and SHA-256 digest, and sign each asset for its exact version, platform, architecture and format.

With a verification key and a supported self-managed installation, select **Download update** and wait for verification. **Install and restart** requires confirmation. Finish active and queued work first and save drafts. After handoff, Ariamist closes AgentKit and the profile through the normal window close path. A successful startup into the expected version confirms update health. For package-manager installations, use the original installation channel. Web, Android and iOS builds omit the desktop updater.

## GitHub Actions release builds

`.github/workflows/linux.yml` resolves HuxerUI and all `Lib-*` dependencies to their upstream default-branch `HEAD` at configure time (recorded in each build's `ariamist-dependencies.txt`); subsequent test steps in the same job reuse those resolved revisions with `ARIAMIST_OFFLINE=ON` so tests run against the exact packaged sources. Standard branch pushes, pull requests and `workflow_dispatch` run the six-target build matrix without publishing a release. Pushing a `v*` tag (for example `v0.1.0`) or running `workflow_dispatch` with a non-empty `release_tag` also runs the **Publish GitHub Release** job once the build matrix finishes.

For automated publishing push the existing `v*` tag to the remote; `gh release create` intentionally omits `--target` so GitHub does not demand a `workflows` scope on commits that edit workflow files. On Windows, host tests copy built DLLs next to `ariamist_tests.exe` before running CTest so `0xc0000135` loader failures do not occur.

macOS, iOS and Web matrix legs are non-blocking (`continue-on-error: true`): macOS runner quota/signing and Web builds are optional for CI releases and their failure never blocks publishing. The release job always runs after the matrix, collects the packages that were produced, and requires a Windows installer plus Linux DEB/RPM packages so an incomplete desktop build fails loudly instead of publishing an empty release. Attached packages are the Windows setup executable, Linux RPM and DEB and split Android release APKs (`arm64-v8a` and `x86_64`). When the repository secrets `ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD` and `ANDROID_KEY_ALIAS` (plus optional `ANDROID_KEY_PASSWORD`) are configured, CI signs and verifies both APKs into `ariamist-<version>-android-<abi>.apk` using a temporary file outside the checkout and deletes it at the end of the job. Without those secrets, CI emits unsigned APKs (`ariamist-<version>-android-<abi>-unsigned.apk`) so they can be signed externally. Never commit a release keystore or generate an ephemeral key for user-facing releases, because Android requires a consistent signing certificate across upgrades. The Web bundle archive and macOS DMG are attached only if their respective non-blocking jobs succeeded. iOS simulator builds are not uploaded as user packages. Note that GitHub Releases created by CI contain CI build outputs, not the Ed25519-signed `update-manifest.json` produced by the offline release tool described above.

## Preparing a desktop release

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
