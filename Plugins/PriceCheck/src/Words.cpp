#include "Words.h"

#include <charconv>
#include <stdexcept>
#include <system_error>
#include <string_view>

const char* const kGameLanguages[9] = { "en", "pt_BR", "ru", "th", "de", "fr", "es", "ja", "ko" };

void Words::Set(const std::string& languageCode, const std::map<std::string, std::string>& texts) {
    const auto text = [&](const char* name) -> const std::string& {
        const auto it = texts.find(name);
        if (it == texts.end() || it->second.empty()) throw std::runtime_error(std::string("the language has no word for ") + name);
        return it->second;
    };
    code = languageCode;
#define X(name, english) name = text(#name);
    PRICECHECK_WORDS(X)
#undef X
}

std::string LanguageOf(const std::string& text) {
    // The first line of an item: its class or, for the few without one, its rarity. The Thai game
    // writes the latter in English.
    static constexpr struct { const char* code; std::string_view itemClass, rarity; } kFirst[] = {
        { "en", "Item Class", "Rarity" },
        { "pt_BR", "Classe do Item", "Raridade" },
        { "ru", "Класс предмета", "Редкость" },
        { "th", "ชนิดไอเทม", "ความหายาก" },
        { "de", "Gegenstandsklasse", "Seltenheit" },
        { "fr", "Classe d'objet", "Rareté" },
        { "es", "Clase de objeto", "Rareza" },
        { "ja", "アイテムクラス", "レアリティ" },
        { "ko", "아이템 종류", "아이템 희귀도" },
    };
    const std::string line = CleanLine(text.substr(0, text.find('\n')));
    for (const auto& f : kFirst) {
        for (const std::string_view word : { f.itemClass, f.rarity }) {
            if (!line.starts_with(word)) continue;
            const size_t next = line.find_first_not_of(' ', word.size());
            if (next != std::string::npos && (line[next] == ':' || line.compare(next, 3, "：") == 0)) return f.code;
        }
    }
    return {};
}

std::optional<double> ToNumber(std::string_view text) {
    if (text.starts_with('+')) text.remove_prefix(1);
    double value = 0.0;
    return std::from_chars(text.data(), text.data() + text.size(), value).ec == std::errc() ? std::optional(value) : std::nullopt;
}

std::string CleanLine(std::string line) {
    for (const std::string_view space : { "\xC2\xA0", "\xE2\x80\xAF" })   // no-break, narrow no-break
        for (size_t at = line.find(space); at != std::string::npos; at = line.find(space, at + 1)) line.replace(at, space.size(), " ");
    constexpr std::string_view kFiller = "\xE3\x85\xA4";                 // an invisible letter of the Portuguese texts
    for (size_t at = line.find(kFiller); at != std::string::npos; at = line.find(kFiller, at)) line.erase(at, kFiller.size());
    for (size_t open = line.find('<'); open != std::string::npos; open = line.find('<', open + 1)) {
        const size_t text = line.find(">{", open), close = text == std::string::npos ? text : line.find('}', text);
        if (close == std::string::npos) break;
        line = line.substr(0, open) + line.substr(text + 2, close - text - 2) + line.substr(close + 1);
    }
    return line;
}
