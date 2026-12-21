#pragma once

#include <filesystem>
#include <span>
#include <string_view>

namespace ariamist::release {
struct Input {
  std::filesystem::path package;
  std::filesystem::path report;
};

void Prepare(const std::filesystem::path& root, std::span<const Input> inputs);
void Finalize(const std::filesystem::path& root, std::string_view public_key);
} // namespace ariamist::release
