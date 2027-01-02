"""Build DesktopUpdater's SHA256SUMS from all uploaded packages on one GitHub release."""
import json
import re
import sys

tag, = sys.argv[1:]
release = json.load(sys.stdin)
if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag) or release["tag_name"] != tag:
    raise SystemExit("Unexpected release tag")

# Only final public package names belong in SHA256SUMS. Ignore the previous
# checksum list, signature sidecars, build reports and unrelated attachments.
package = re.compile(
    rf"ariamist-{re.escape(tag[1:])}-"
    r"(?:windows-(?:x86_64|x86|arm64)\.exe|macos-(?:x86_64|arm64)\.dmg|"
    r"linux-(?:x86_64|x86|arm64)\.(?:deb|rpm|AppImage)|"
    r"android-(?:x86_64|arm64)(?:-unsigned)?\.apk|web-wasm(?:32|64)\.tar\.gz)"
)
sums = {}
for asset in release["assets"]:
    name = asset["name"]
    if not package.fullmatch(name):
        continue
    digest = asset.get("digest") or ""
    if (name in sums or asset["state"] != "uploaded" or asset["size"] <= 0
            or not re.fullmatch(r"sha256:[0-9a-f]{64}", digest)):
        raise SystemExit(f"Invalid or incomplete release asset: {name}")
    sums[name] = digest.removeprefix("sha256:")

if not sums:
    raise SystemExit("No packages found for this release")
for name in sorted(sums):
    print(f"{sums[name]}  {name}")
