#!/usr/bin/env bash
# Use the newest complete stable Linux release, including during a partial rollout.
set -euo pipefail
dest=${1:?output directory}
mkdir -p "$dest/apt/pool/main" "$dest/rpm"
release=$(gh api --paginate --slurp repos/ariamist/ariamist/releases | jq -ce '
  [ .[][] | select(.draft == false and .prerelease == false)
    | select(.tag_name | test("^v[0-9]+[.][0-9]+[.][0-9]+$"))
    | (.tag_name[1:]) as $v
    | .assets |= map(select(.state == "uploaded" and
        (.name == "org.ariamist.app-\($v).deb" or .name == "org.ariamist.app-\($v).rpm")))
    | select(.assets | length == 2)
  ] | max_by(.published_at) // error("No complete stable Linux release")')
version=$(jq -r '.tag_name[1:]' <<<"$release")
for ext in deb rpm; do
  name="org.ariamist.app-$version.$ext"
  digest=$(jq -er --arg n "$name" '.assets[] | select(.name == $n) | .digest' <<<"$release")
  [[ $digest =~ ^sha256:[0-9a-f]{64}$ ]]
  path="$dest/rpm/$name"
  if [[ $ext == deb ]]; then path="$dest/apt/pool/main/$name"; fi
  curl -fsSL --proto '=https' --retry 3 "https://github.com/ariamist/ariamist/releases/download/v$version/$name" -o "$path"
  echo "${digest#sha256:}  $path" | sha256sum --check
done
deb="$dest/apt/pool/main/org.ariamist.app-$version.deb"
[[ $(dpkg-deb -f "$deb" Package) == org.ariamist.app ]]
[[ $(dpkg-deb -f "$deb" Version) == "$version" ]]
[[ $(dpkg-deb -f "$deb" Architecture) == amd64 ]]
[[ $(rpm -qp --qf '%{NAME} %{VERSION} %{ARCH}' "$dest/rpm/org.ariamist.app-$version.rpm") == "org.ariamist.app $version x86_64" ]]
