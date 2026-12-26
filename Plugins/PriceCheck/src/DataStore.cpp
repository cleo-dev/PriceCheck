#include "DataStore.h"

#include "Files.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <stdexcept>

using nlohmann::json;

namespace {

constexpr int kFormat = 1;                       // of the tables; a newer one needs a newer plugin
constexpr std::time_t kInterval = 12 * 60 * 60;
constexpr const char* kTables[] = { "stats.json", "items.json", "icons.json" };
constexpr const char* kOfficial[] = { "stats", "items", "static" };

struct Manifest {
    std::string date;
    std::map<std::string, std::string> hashes;
};

// Throws when the text is not a manifest this version understands.
Manifest ParseManifest(const std::string& text) {
    const json j = json::parse(text);
    if (j.at("format").get<int>() != kFormat) throw std::runtime_error("the tables need a newer version of the plugin");
    Manifest m;
    m.date = j.at("date").get<std::string>();
    m.hashes = j.at("files").get<std::map<std::string, std::string>>();
    for (const char* name : kTables) (void)m.hashes.at(name);
    return m;
}

// The date of a folder whose files are all what its manifest says; "" otherwise.
std::string VerifiedDate(const std::filesystem::path& folder) {
    try {
        const Manifest m = ParseManifest(ReadFile(folder / "manifest.json").value_or(""));
        for (const char* name : kTables)
            if (Sha256(ReadFile(folder / name).value_or("")) != m.hashes.at(name)) return {};
        return m.date;
    } catch (const std::exception&) {
        return {};
    }
}

std::string LanguageFile(const std::string& code) { return "lang/" + code + ".json"; }

// `wait` becomes the seconds a site asks to stay away.
std::string Fetch(HttpClient& http, const std::wstring& path, int& wait) {
    HttpResponse r = http.Get(path);
    if (!r.ok) throw std::runtime_error("no connection");
    if (const auto it = r.headers.find("retry-after"); it != r.headers.end() && r.status != 200) wait = (std::max)(wait, std::atoi(it->second.c_str()));
    if (r.status != 200) throw std::runtime_error("HTTP " + std::to_string(r.status));
    return std::move(r.body);
}

void MergeOfficial(GameData& data, const std::string& name, const std::string& text) {
    if (name == "stats") data.MergeOfficialStats(text);
    else if (name == "items") data.MergeOfficialItems(text);
    else data.MergeOfficialCurrencies(text);
}

std::wstring Wide(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }

}  // namespace

DataStore::DataStore(const std::filesystem::path& bundled, const std::filesystem::path& cache, bool updates, std::string language)
    : m_bundled(bundled), m_cache(cache), m_updates(updates), m_language(std::move(language)) {
    m_worker.Post([this] { Load(); });
    CheckIfDue();
}

std::shared_ptr<const GameData> DataStore::Data() const {
    std::lock_guard lock(m_mutex);
    return m_data;
}

DataStatus DataStore::Status() const {
    std::lock_guard lock(m_mutex);
    return m_status;
}

void DataStore::SetLanguage(const std::string& code) {
    {
        std::lock_guard lock(m_mutex);
        if (m_language == code) return;
        m_language = code;
    }
    m_worker.Post([this] { Load(); });
}

std::string DataStore::Language() const {
    std::lock_guard lock(m_mutex);
    return m_language;
}

void DataStore::SetUpdates(bool on) {
    if (m_updates.exchange(on) || !on) return;
    std::lock_guard lock(m_mutex);
    m_nextCheck = 0;                         // the check found them off and put itself off
}

void DataStore::CheckIfDue() {
    {
        std::lock_guard lock(m_mutex);
        const std::time_t now = std::time(nullptr);
        if (now < m_nextCheck) return;
        m_nextCheck = now + kInterval;       // Check sets the real one
    }
    m_worker.Post([this] { Check(false); });
}

void DataStore::CheckSoon() {
    {
        std::lock_guard lock(m_mutex);
        const std::time_t now = std::time(nullptr);
        if (!m_updates || now < (std::max)(m_status.checked, m_lastAsked) + 60 * 60) return;
        m_lastAsked = now;
    }
    m_worker.Post([this] { Check(true); });
}

void DataStore::Repair() {
    m_worker.Post([this] {
        std::error_code error;
        for (const char* folder : { "official", "images" }) std::filesystem::remove_all(m_cache / folder, error);
        std::filesystem::remove(m_cache / "checked.json", error);
        Load();
        Check(true);
    });
}

void DataStore::Load() {
    const std::filesystem::path official = m_cache / "official";
    std::error_code ignored;
    for (const char* folder : { "tables", "new" }) std::filesystem::remove_all(m_cache / folder, ignored);   // versions up to 1.5.1 downloaded tables

    const std::string language = Language();
    std::string date, problem;
    auto data = std::make_shared<GameData>();
    try {
        data->Load(m_bundled);
        date = VerifiedDate(m_bundled);
    } catch (const std::exception& e) {
        problem = e.what();
        data.reset();
    }
    if (data) {
        if (language != "en") {
            try { data->LoadLanguage(m_bundled / LanguageFile(language)); }
            catch (const std::exception& e) { problem = e.what(); }
        }
        for (const char* name : kOfficial) {
            const auto text = ReadFile(official / (std::string(name) + ".json"));
            if (!text) continue;
            try { MergeOfficial(*data, name, *text); }
            catch (const std::exception&) { std::filesystem::remove(official / (std::string(name) + ".json"), ignored); }
        }
    }

    std::time_t checked = 0;
    if (const auto text = ReadFile(m_cache / "checked.json")) {
        const json j = json::parse(*text, nullptr, false);
        if (j.is_object() && j.contains("checked") && j["checked"].is_number_integer()) checked = j["checked"].get<std::time_t>();
    }
    std::lock_guard lock(m_mutex);
    m_data = std::move(data);
    m_status.date = date;
    m_status.language = language;
    m_status.problem = problem;
    m_status.checked = (std::min)(checked, std::time(nullptr));
    ++m_status.generation;
}

void DataStore::Check(bool force) {
    if (!m_updates && !force) return;
    {
        std::lock_guard lock(m_mutex);
        const std::time_t due = m_status.checked + kInterval;
        if (!force && std::time(nullptr) < due) {
            m_nextCheck = due;
            return;
        }
        m_status.working = true;
    }
    std::string problem;
    m_wait = 0;
    try {
        problem = UpdateOfficial();
        Load();
    } catch (const std::exception& e) {
        problem = e.what();
    }

    const std::time_t now = std::time(nullptr);
    if (problem.empty()) WriteFileSafely(m_cache / "checked.json", json{ { "checked", now } }.dump());
    std::lock_guard lock(m_mutex);
    m_status.working = false;
    if (problem.empty()) {
        m_failures = 0;
        m_status.checked = now;
        m_nextCheck = now + kInterval;
    } else {
        // Again after 2, 10 and 30 minutes, then every 2 hours.
        static constexpr int kMinutes[] = { 2, 10, 30, 120 };
        m_nextCheck = now + (std::max)(60 * kMinutes[(std::min)(m_failures++, 3)], (std::min)(m_wait, 24 * 60 * 60) + 30);
        m_status.problem = problem;
    }
}

std::string DataStore::UpdateOfficial() {
    try {
        HttpClient http(L"pathofexile2.com", m_worker.Stop());
        for (const char* name : kOfficial) {
            const std::string text = Fetch(http, L"/api/trade/data/" + Wide(name), m_wait);
            GameData scratch;
            MergeOfficial(scratch, name, text);   // throws when it is not that list
            if (!WriteFileSafely(m_cache / "official" / (std::string(name) + ".json"), text))
                throw std::runtime_error("the cache folder cannot be written");
        }
        return {};
    } catch (const std::exception& e) {
        return std::string("pathofexile2.com: ") + e.what();
    }
}
