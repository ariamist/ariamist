#!/bin/sh
# Install Ariamist from its official repository. Package hooks only configure it.
set -eu

keep_source() {
  echo "Keeping existing Ariamist repository in $1." >&2
  if [ -z "$bundled" ]; then
    echo 'Automatic installation skipped. Check your custom repository configuration.' >&2
    return 1
  fi
}

main() {
  base=https://ariamist.github.io/ariamist
  key_sha256=50bd5e34ed52d4cde250af8e20433cb0a2f51bfd294f2ba5847c6d3215371e21

  if [ "$(id -u)" != 0 ]; then
    echo 'Run this script as root (sudo sh).' >&2
    exit 1
  fi
  if [ "$(uname -m)" != x86_64 ]; then
    echo 'Ariamist Linux packages currently require x86_64.' >&2
    exit 1
  fi
  # Package hooks supply a local key and must never start a nested transaction.
  bundled=
  if [ "${1:-}" = --package ]; then
    manager=$2
    bundled=/usr/share/ariamist/ariamist.asc
  elif command -v apt-get >/dev/null && command -v dpkg >/dev/null && [ "$(dpkg --print-architecture)" = amd64 ]; then
    manager=apt
  elif command -v dnf >/dev/null && command -v rpm >/dev/null; then
    manager=dnf
  else
    echo 'Ariamist needs APT (amd64) or DNF (x86_64).' >&2
    exit 1
  fi

  tmp=$(mktemp -d)
  trap 'rm -f "$tmp/key" "$tmp/source"; rmdir "$tmp"' EXIT
  if [ "$manager" = apt ]; then
    key=/etc/apt/keyrings/ariamist.asc
    source=/etc/apt/sources.list.d/ariamist.list
    set -- /etc/apt/sources.list /etc/apt/sources.list.d/*.list /etc/apt/sources.list.d/*.sources
    echo "deb [arch=amd64 signed-by=$key] $base/apt stable main" > "$tmp/source"
  else
    key=/etc/pki/rpm-gpg/RPM-GPG-KEY-ariamist
    source=/etc/yum.repos.d/ariamist.repo
    set -- /etc/yum.repos.d/*.repo
    cat > "$tmp/source" <<REPO
[ariamist]
name=Ariamist
baseurl=$base/rpm/
enabled=1
gpgkey=file://$key
gpgcheck=1
repo_gpgcheck=1
REPO
  fi
  # Respect custom and disabled repositories, even under a different name.
  for file do
    if [ "$file" != "$source" ] && [ -f "$file" ] &&
       grep -Fq -e "$base/apt" -e "$base/rpm" -e '[ariamist]' "$file"; then
      keep_source "$file"
      return
    fi
  done
  if [ -e "$source" ] || [ -L "$source" ]; then
    if [ -L "$source" ] || [ ! -f "$source" ] || ! cmp -s "$source" "$tmp/source"; then
      keep_source "$source"
      return
    fi
  fi
  if [ -L "$key" ] || { [ -e "$key" ] && [ ! -f "$key" ]; }; then
    echo "Cannot verify existing Ariamist key at $key." >&2
    return 1
  fi
  if [ -f "$key" ]; then
    candidate=$key
  elif [ -n "$bundled" ]; then
    candidate=$bundled
  else
    candidate=$tmp/key
    curl -qfsSL --proto '=https' --retry 3 "$base/ariamist.asc" -o "$candidate"
  fi
  if ! printf '%s  %s\n' "$key_sha256" "$candidate" | sha256sum -c --status; then
    echo 'Ariamist signing key checksum mismatch. No files changed.' >&2
    return 1
  fi
  if [ ! -f "$key" ]; then install -Dm644 "$candidate" "$key"; fi
  if [ ! -f "$source" ]; then install -Dm644 "$tmp/source" "$source"; fi
  if [ -n "$bundled" ]; then return 0; fi
  if [ "$manager" = apt ]; then
    apt-get update -o "Dir::Etc::sourcelist=$source" -o Dir::Etc::sourceparts=- \
      -o APT::Get::List-Cleanup=false -o APT::Update::Error-Mode=any
    apt-get install -y --no-remove ariamist
  else
    # The repository publishes one version at a time. A cached index can point to a removed RPM.
    dnf -y --refresh --repo=ariamist --setopt=ariamist.skip_if_unavailable=False makecache
    # Keep distribution repositories enabled for runtime dependencies.
    dnf -y install ariamist
  fi
  echo 'Ariamist installed. Run ariamist to launch it.'
}

main "$@"
