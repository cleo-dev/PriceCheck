#include "Session.h"

#include "Files.h"

#include <Windows.h>
#include <wincrypt.h>

#include <algorithm>

#pragma comment(lib, "crypt32.lib")

std::string CleanSession(const std::string& pasted) {
    std::string text;
    for (const char c : pasted)
        if (static_cast<unsigned char>(c) > ' ' && c != ';' && c != '"') text += c;
    if (constexpr std::string_view kName = "POESESSID"; text.starts_with(kName) && text.size() > kName.size() && (text[kName.size()] == '=' || text[kName.size()] == ':'))
        text.erase(0, kName.size() + 1);
    const bool good = text.size() >= 20 && text.size() <= 128 && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    });
    return good ? text : std::string();
}

bool SaveSession(const std::filesystem::path& file, const std::string& session) {
    if (session.empty()) {
        std::error_code error;
        std::filesystem::remove(file, error);
        return !error;
    }
    DATA_BLOB in{ static_cast<DWORD>(session.size()), reinterpret_cast<BYTE*>(const_cast<char*>(session.data())) }, out{};
    if (!CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    const std::string sealed(reinterpret_cast<const char*>(out.pbData), out.cbData);
    LocalFree(out.pbData);
    return WriteFileSafely(file, sealed);
}

std::string LoadSession(const std::filesystem::path& file) {
    const auto sealed = ReadFile(file);
    if (!sealed || sealed->empty()) return {};
    DATA_BLOB in{ static_cast<DWORD>(sealed->size()), reinterpret_cast<BYTE*>(const_cast<char*>(sealed->data())) }, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};   // of another user or computer
    const std::string session(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return CleanSession(session);
}
