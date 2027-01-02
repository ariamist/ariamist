#!/usr/bin/env bash
# Use the newest complete stable Linux release, including during a partial rollout.
set -euo pipefail
dest=${1:?output directory}
mkdir -p "$dest/apt/pool/main" "$dest/rpm"
release=$(gh api --paginate --slurp repos/ariamist/ariamist/releases | jq -ce '
  [ .[][] | select(.draft == false and .prerelease == false)
    | select(.tag_name | test("^v[0-9]+[.][0-9]+[.][0-9]+$"))
    | (.tag_name[1:]) as $v
    | [.assets[] | select(.state == "uploaded")] as $assets
    | .assets = [("deb", "rpm") as $ext
        | first(("ariamist-\($v)-linux-x86_64.\($ext)", "ariamist-\($v).\($ext)") as $name
                | $assets[] | select(.name == $name))]
    | select(.assets | length == 2)
  ] | max_by(.published_at) // error("No complete stable Linux release")')
version=$(jq -r '.tag_name[1:]' <<<"$release")
for ext in deb rpm; do
  name=$(jq -er --arg ext ".$ext" '.assets[] | select(.name | endswith($ext)) | .name' <<<"$release")
  digest=$(jq -er --arg n "$name" '.assets[] | select(.name == $n) | .digest' <<<"$release")
  [[ $digest =~ ^sha256:[0-9a-f]{64}$ ]]
  filename="ariamist-$version-linux-x86_64.$ext"
  if [[ $ext == deb ]]; then
    deb="$dest/apt/pool/main/$filename"
    path=$deb
  else
    rpm_file="$dest/rpm/$filename"
    path=$rpm_file
  fi
  curl -fsSL --proto '=https' --retry 3 "https://github.com/ariamist/ariamist/releases/download/v$version/$name" -o "$path"
  echo "${digest#sha256:}  $path" | sha256sum --check
done
[[ $(dpkg-deb -f "$deb" Package) == ariamist ]]
[[ $(dpkg-deb -f "$deb" Version) == "$version" ]]
[[ $(dpkg-deb -f "$deb" Architecture) == amd64 ]]
[[ $(rpm -qp --qf '%{NAME} %{VERSION} %{ARCH}' "$rpm_file") == "ariamist $version x86_64" ]]
