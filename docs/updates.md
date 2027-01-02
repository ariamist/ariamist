# Desktop updates

[Overview](../README.md) · [Build guide](build.md) · [Platform matrix](release-matrix.md)

On Linux, Windows and macOS, open **Settings → Check for updates**. The displayed version comes from CMake’s project version. A manual check queries the public stable releases of [ariamist/ariamist](https://github.com/ariamist/ariamist/releases) without model credentials. No check runs in the background. A missing release or compatible package is reported as no newer compatible version. A denied or rate-limited request can be retried later.

Default builds only check release metadata. For a distribution build, set `-DARIAMIST_UPDATE_PUBLIC_KEY=<base64-public-key>` to the Base64 encoding of the raw 32-byte Ed25519 **public** key. Keep the private signing key outside this project. Attach `update-manifest.json` and the matching desktop packages to a stable GitHub release. Follow the [updater manifest and signing format](https://github.com/HuxerUI/Lib-DesktopUpdater#update-manifest-and-signing). Use HTTPS GitHub release asset URLs, declare the package size and SHA-256 digest, and sign each asset for its exact version, platform, architecture and format.

With a verification key and a supported self-managed installation, select **Download update** and wait for verification. **Install and restart** requires confirmation. Finish active and queued work first and save drafts. After handoff, Ariamist closes AgentKit and the profile through the normal window close path. A successful startup into the expected version confirms update health. For package-manager installations, use the original installation channel. Web, Android and iOS builds omit the desktop updater.

## GitHub Actions release builds

`.github/workflows/linux.yml` resolves HuxerUI and all `Lib-*` dependencies to their upstream default-branch `HEAD` at configure time (recorded in each build's `ariamist-dependencies.txt`). Subsequent test steps in the same job reuse those resolved revisions with `ARIAMIST_OFFLINE=ON` so tests run against the exact packaged sources. Standard branch pushes, pull requests and `workflow_dispatch` run the six-target build matrix without publishing a release. A version tag or workflow dispatch with a matching `release_tag` publishes each platform after its own checks pass. The [release naming table](build.md#publishing-a-tag) lists the public filenames. The CI archive retains the original toolchain filenames.

The publisher uses the existing tag and checks its commit before uploading. On Windows, host tests copy built DLLs next to `ariamist_tests.exe` before running CTest.

Android CI uses `ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS` and optionally `ANDROID_KEY_PASSWORD` to sign and verify both APKs. Keep the release keystore outside the repository and use the same signing certificate for upgrades. Without signing secrets, the APKs keep the `-unsigned` suffix for external signing. iOS simulator builds stay in Actions. Automated releases omit the offline `update-manifest.json` described below.

## Preparing a desktop release

Set `ARIAMIST_UPDATE_PUBLIC_KEY` when configuring **each desktop Release build**. Use the same Base64 public key for every target. The build report records the SHA-256 digest of the Base64 text. Default builds have an empty digest and cannot be prepared as update candidates.

Build the offline release tool with `cmake --build build --target ariamist_release`. The tool accepts one or more pairs of a package and its corresponding `ariamist-build.txt`. Use the final OS-signed files after Windows signing or macOS notarization. Keep the matching dependency reports and test results for the release record.

```bash
build/ariamist_release prepare candidate \
  dist/linux/ariamist-0.1.0-linux-x86_64.AppImage linux-build/ariamist-build.txt \
  dist/windows/ariamist-0.1.0-windows-x86_64.exe windows-build/ariamist-build.txt \
  dist/macos/ariamist-0.1.0-macos-arm64.dmg macos-build/ariamist-build.txt
```

The release tool normalizes input names when staging packages. For example, `x64` in the updater protocol and signing payload maps to `x86_64` in the public package filename.

Choose a new output directory. The tool creates it and refuses to reuse an existing directory. For each `candidate/<platform>-<arch>.payload`, have the external signer sign the exact file bytes using Ed25519. Put the standard single-line Base64 signature in the matching `.sig` file, for example `candidate/linux-x64.sig`. Keep private keys out of the build and staging directories. Then run

```bash
build/ariamist_release finalize candidate "$ARIAMIST_UPDATE_PUBLIC_KEY"
```

The tool recomputes package hashes, checks the build reports and verifies each detached signature through Lib-DesktopUpdater. It writes `candidate/packages/update-manifest.json` only after every target passes. Upload just the contents of `candidate/packages/` to the matching `v<version>` stable release without changing filenames. The tool trusts the supplied build reports for version and CPU architecture. Run native installation and signature checks separately. Nothing is uploaded by either command.
