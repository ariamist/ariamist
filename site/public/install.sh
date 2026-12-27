#!/bin/sh
# Add the official Ariamist repository only. No application is installed.
set -eu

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
  if command -v apt-get >/dev/null && command -v dpkg >/dev/null && [ "$(dpkg --print-architecture)" = amd64 ]; then
    manager=apt
    key=/etc/apt/keyrings/ariamist.asc
    source=/etc/apt/sources.list.d/ariamist.list
  elif command -v dnf >/dev/null && command -v rpm >/dev/null; then
    manager=dnf
    key=/etc/pki/rpm-gpg/RPM-GPG-KEY-ariamist
    source=/etc/yum.repos.d/ariamist.repo
  else
    echo 'Ariamist needs APT (amd64) or DNF (x86_64).' >&2
    exit 1
  fi

  tmp=$(mktemp -d)
  trap 'rm -f "$tmp/key" "$tmp/source"; rmdir "$tmp"' EXIT
  curl -qfsSL --proto '=https' --retry 3 "$base/ariamist.asc" -o "$tmp/key"
  if ! printf '%s  %s\n' "$key_sha256" "$tmp/key" | sha256sum -c --status; then
    echo 'Ariamist signing key checksum mismatch. No files changed.' >&2
    exit 1
  fi
  if [ "$manager" = apt ]; then
    echo "deb [arch=amd64 signed-by=$key] $base/apt stable main" > "$tmp/source"
  else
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
  install -Dm644 "$tmp/key" "$key"
  install -Dm644 "$tmp/source" "$source"
  if [ "$manager" = apt ]; then
    apt-get update -o "Dir::Etc::sourcelist=$source" -o Dir::Etc::sourceparts=- \
      -o APT::Get::List-Cleanup=false -o APT::Update::Error-Mode=any
  else
    dnf -y --repo=ariamist --setopt=ariamist.skip_if_unavailable=False makecache
  fi
  echo "Ariamist repository configured. To install, run: sudo $manager install org.ariamist.app"
}

main
