// Offline desktop release preparation. No private key or network access is needed.
#include "manifest.h"

#include <huxerui/desktopupdater.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace ariamist::release {
namespace {
namespace fs = std::filesystem;
namespace du = huxerui::desktopupdater;
using Json = nlohmann::json;

std::string Read(const fs::path& path, std::uint64_t limit = 8192) {
  if (!fs::is_regular_file(fs::symlink_status(path))) throw std::runtime_error("Expected a regular file");
  const auto size = fs::file_size(path);
  if (!size || size > limit) throw std::runtime_error("Invalid input size");
  std::string bytes(size, '\0');
  std::ifstream file(path, std::ios::binary);
  if (!file.read(bytes.data(), size) || file.peek() != EOF) throw std::runtime_error("Could not read input");
  return bytes;
}

void Write(const fs::path& path, std::string_view text) {
  if (fs::exists(fs::symlink_status(path))) throw std::runtime_error("Refusing to replace an existing file");
  std::ofstream file(path, std::ios::binary);
  file.write(text.data(), text.size());
  file.close();
  if (!file) throw std::runtime_error("Could not write output");
}

auto Bytes(std::string_view text) {
  return std::as_bytes(std::span{text.data(), text.size()});
}

struct Package {
  du::SemVer version;
  du::ReleaseAsset asset;
  std::string id;
  std::string name;
  std::string key_digest;

  std::string Payload(const fs::path& path) {
    auto data = Read(path, du::VerificationPolicy{}.max_package_bytes);
    asset.sha256_hex = du::ComputeSha256Hex(Bytes(data));
    asset.size_bytes = data.size();
    return du::CanonicalSignaturePayload(version, asset);
  }
};

Package FromReport(std::string_view text) {
  std::map<std::string, std::string> fields;
  while (!text.empty()) {
    auto end = text.find('\n');
    auto line = text.substr(0, end);
    if (line.ends_with('\r')) line.remove_suffix(1);
    auto split = line.find('=');
    if (!split || split == line.npos || !fields.emplace(line.substr(0, split), line.substr(split + 1)).second)
      throw std::runtime_error("Malformed build report");
    if (end == text.npos) break;
    text.remove_prefix(end + 1);
  }
  auto version = du::SemVer::Parse(fields["version"], false);
  if (!version || !version->prerelease.empty() || !version->build_metadata.empty() ||
      fields["configuration"] != "Release" || fields["update_key_sha256"].size() != 64)
    throw std::runtime_error("Expected a stable Release build configured with an update verification key");
  du::ReleaseAsset asset;
  const auto& os = fields["target"];
  const auto& arch = fields["architecture"];
  std::string suffix;
  if (os == "linux") {
    asset.platform = du::PlatformKind::Linux;
    asset.format = du::PackageFormat::LinuxAppImage;
    suffix = ".AppImage";
  } else if (os == "windows") {
    asset.platform = du::PlatformKind::Windows;
    asset.format = du::PackageFormat::WindowsSetupExe;
    suffix = ".exe";
  } else if (os == "macos") {
    asset.platform = du::PlatformKind::MacOS;
    asset.format = du::PackageFormat::MacOsDmg;
    suffix = ".dmg";
  } else throw std::runtime_error("Unsupported update target");
  if (arch == "x86_64" || arch == "AMD64" || arch == "amd64" || arch == "x64") asset.architecture = du::Architecture::X64;
  else if (arch == "arm64" || arch == "aarch64" || arch == "ARM64") asset.architecture = du::Architecture::Arm64;
  else if (arch == "x86" || arch == "i686" || arch == "Win32") asset.architecture = du::Architecture::X86;
  else throw std::runtime_error("Unsupported or ambiguous architecture");
  auto id = os + "-" + std::string(du::ToString(asset.architecture));
  // Keep the updater's protocol identifier (x64) separate from the public filename.
  const auto public_arch = asset.architecture == du::Architecture::X64 ? "x86_64" : du::ToString(asset.architecture);
  auto name = "ariamist-" + version->ToString() + "-" + os + "-" + std::string(public_arch) + suffix;
  asset.url = "https://github.com/ariamist/ariamist/releases/download/v" + version->ToString() + "/" + name;
  return {*version, std::move(asset), id, name, fields["update_key_sha256"]};
}

struct Batch {
  std::set<std::string> targets;
  std::string version;
  std::string key_digest;

  void Add(const Package& package) {
    if (targets.empty()) {
      version = package.version.ToString();
      key_digest = package.key_digest;
    }
    if (!targets.insert(package.id).second || version != package.version.ToString() || key_digest != package.key_digest)
      throw std::runtime_error("Duplicate target, mixed versions or incompatible verification keys");
  }
};

} // namespace

void Prepare(const fs::path& root, std::span<const Input> inputs) {
  if (inputs.empty()) throw std::runtime_error("Missing packages");
  Batch batch;
  if (!fs::create_directory(root)) throw std::runtime_error("Select a new output directory");
  fs::create_directory(root / "packages");
  for (const auto& [source, metadata] : inputs) {
    auto report = Read(metadata);
    auto package = FromReport(report);
    batch.Add(package);
    if (source.extension() != fs::path(package.name).extension() ||
        !fs::is_regular_file(fs::symlink_status(source)))
      throw std::runtime_error("Wrong package type for the build report");
    const auto path = root / "packages" / package.name;
    fs::copy_file(source, path);
    Write(root / (package.id + ".build"), report);
    Write(root / (package.id + ".payload"), package.Payload(path));
  }
  // A partial preparation cannot be finalized.
  Write(root / "targets.json", Json(batch.targets).dump());
}

void Finalize(const fs::path& root, std::string_view key) {
  auto verifier = du::Ed25519PublicKey::FromBase64(key);
  if (!verifier) throw std::runtime_error("Expected a Base64 Ed25519 public key");
  auto digest = du::ComputeSha256Hex(Bytes(key));
  auto targets = Json::parse(Read(root / "targets.json")).get<std::vector<std::string>>();
  if (targets.empty()) throw std::runtime_error("Missing release targets");
  Batch batch;
  Json assets = Json::array();
  std::map<std::string, std::string> signatures;
  std::string checksums;
  std::set<fs::path> expected;
  for (const auto& id : targets) {
    if (id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != id.npos)
      throw std::runtime_error("Invalid release target");
    auto package = FromReport(Read(root / (id + ".build")));
    batch.Add(package);
    if (package.id != id || digest != package.key_digest) throw std::runtime_error("Target or build key mismatch");
    const auto payload = package.Payload(root / "packages" / package.name);
    if (payload != Read(root / (id + ".payload"))) throw std::runtime_error("Package changed after preparation");
    auto signature = Read(root / (id + ".sig"), 128);
    while (signature.ends_with('\n') || signature.ends_with('\r')) signature.pop_back();
    if (!du::VerifyEd25519Signature(Bytes(payload), signature, *verifier))
      throw std::runtime_error("Signature did not verify for " + id);
    const auto& asset = package.asset;
    expected.insert(package.name);
    checksums += asset.sha256_hex + "  " + package.name + "\n";
    signatures.emplace(package.name, signature);
    assets.push_back({{"platform", du::ToString(asset.platform)}, {"arch", du::ToString(asset.architecture)},
                      {"format", du::ToString(asset.format)}, {"url", asset.url}, {"sha256", asset.sha256_hex},
                      {"size", *asset.size_bytes}, {"ed25519_sig", signature}});
  }
  for (const auto& file : fs::directory_iterator(root / "packages"))
    if (!expected.erase(file.path().filename())) throw std::runtime_error("Unexpected file in packages directory");
  if (!expected.empty()) throw std::runtime_error("Missing package");
  Json manifest = {{"schema_version", 1}, {"channel", "stable"}, {"version", batch.version}, {"assets", assets}};
  // GitHub fallback uses the same canonical Ed25519 payload as the manifest.
  for (const auto& [name, signature] : signatures)
    Write(root / "packages" / (name + ".sig"), signature + "\n");
  Write(root / "packages/SHA256SUMS", checksums);
  Write(root / "packages/update-manifest.json", manifest.dump(2) + "\n");
}
} // namespace ariamist::release
