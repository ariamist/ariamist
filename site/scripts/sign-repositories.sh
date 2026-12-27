#!/usr/bin/env bash
# Read the dedicated signing key from stdin. Only public data goes into the site.
set -euo pipefail
root=$(realpath "${1:?repository root}")
public="$root/ariamist.asc"
export GNUPGHOME
GNUPGHOME=$(mktemp -d)
trap 'gpgconf --kill all; rm -rf "$GNUPGHOME"' EXIT
gpg --batch --import
key=$(gpg --batch --with-colons --show-keys "$public" | awk -F: '$1 == "fpr" {print $10; exit}')
[[ $key =~ ^[A-F0-9]{40}$ ]]
gpg --batch --list-secret-keys "$key" >/dev/null
gpg --batch --dearmor -o "$GNUPGHOME/verify.gpg" "$public"
sign=(gpg --batch --local-user "$key" --digest-algo SHA256)
verify=(gpgv --keyring "$GNUPGHOME/verify.gpg")

cd "$root/apt"
index=dists/stable/main/binary-amd64
mkdir -p "$index"
apt-ftparchive packages pool > "$index/Packages"
grep -qx 'Package: org.ariamist.app' "$index/Packages"
gzip -kn "$index/Packages"
cd dists/stable
apt-ftparchive -o APT::FTPArchive::Release::Origin=Ariamist \
  -o APT::FTPArchive::Release::Label=Ariamist \
  -o APT::FTPArchive::Release::Suite=stable \
  -o APT::FTPArchive::Release::Codename=stable \
  -o APT::FTPArchive::Release::Architectures=amd64 \
  -o APT::FTPArchive::Release::Components=main release . > ../Release.tmp
mv ../Release.tmp Release
"${sign[@]}" --clearsign -o InRelease Release
"${sign[@]}" --armor --detach-sign -o Release.gpg Release
"${verify[@]}" InRelease

cd "$root/rpm"
# Sign a copy on Pages. Keep the original GitHub Release asset unchanged.
rpmsign --define "_gpg_name $key" --define "__gpg $(command -v gpg)" \
  --define "_gpg_digest_algo sha256" --addsign ./*.rpm
rpm --dbpath "$GNUPGHOME/rpmdb" --import "$public"
rpmkeys --dbpath "$GNUPGHOME/rpmdb" --checksig ./*.rpm
createrepo_c --checksum sha256 .
"${sign[@]}" --armor --detach-sign repodata/repomd.xml
"${verify[@]}" repodata/repomd.xml.asc repodata/repomd.xml
