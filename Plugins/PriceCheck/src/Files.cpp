#include "Files.h"

#include <Windows.h>
#include <bcrypt.h>

#include <fstream>
#include <iterator>

#pragma comment(lib, "bcrypt.lib")

std::optional<std::string> ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    return std::string{ std::istreambuf_iterator<char>(file), {} };
}

bool WriteFileSafely(const std::filesystem::path& path, const std::string& content) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::filesystem::path temporary = path;
    temporary += L".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(content.data(), static_cast<std::streamsize>(content.size()));
        file.flush();
        if (!file) return false;
    }
    std::filesystem::rename(temporary, path, error);   // replaces the old file
    return !error;
}

std::string Sha256(const std::string& content) {
    unsigned char hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(content.data())),
                   static_cast<ULONG>(content.size()), hash, sizeof(hash)) < 0)
        return {};
    std::string hex;
    for (const unsigned char b : hash) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}
