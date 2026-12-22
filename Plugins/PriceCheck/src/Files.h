// Small files that must never be found half written, and the check of downloaded ones.
#pragma once

#include <filesystem>
#include <optional>
#include <string>

std::optional<std::string> ReadFile(const std::filesystem::path& path);
// Writes beside the file and swaps it in, so a crash leaves the old one. Makes the folder.
bool WriteFileSafely(const std::filesystem::path& path, const std::string& content);
std::string Sha256(const std::string& content);   // lower case hex; "" on failure
