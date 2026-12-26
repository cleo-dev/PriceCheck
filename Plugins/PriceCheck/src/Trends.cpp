#include "Trends.h"

#include "GameData.h"
#include "HttpClient.h"
#include "TradeService.h"

#include "../lib/nlohmann/json.hpp"

using nlohmann::json;
using Clock = std::chrono::steady_clock;

std::string UniqueKind(const std::string& category) {
    if (IsWeapon(category)) return "UniqueWeapons";
    if (category == "Ring" || category == "Amulet" || category == "Belt") return "UniqueAccessories";
    if (category == "Jewel") return "UniqueJewels";
    if (category == "Flask") return "UniqueFlasks";
    if (category == "Charm") return "UniqueCharms";
    if (category == "Relic") return "UniqueSanctumRelics";
    if (category == "TowerAugment") return "UniqueTablets";
    return TradeCategory(category).starts_with("armour.") ? "UniqueArmours" : "";
}

std::string CurrencyKind(const std::string& group) {
    for (const char* same : { "Currency", "Fragments", "Runes", "Essences", "Delirium", "Breach", "Ritual", "Abyss", "Expedition",
                              "UncutGems", "LineageSupportGems", "Verisium" })
        if (group == same) return same;
    return group == "Vaal" ? "SoulCores" : "";
}

bool ParseTrends(const std::string& body, std::vector<TrendEntry>& entries, TrendRates& rates) {
    const json answer = json::parse(body, nullptr, false);
    if (!answer.is_object() || !answer.contains("lines") || !answer["lines"].is_array()) return false;
    try {
        const json& core = answer.at("core");
        if (core.at("primary") != "divine") return false;   // the unit of every price below
        rates.chaosPerDivine = core.at("rates").value("chaos", 0.0);
        rates.exaltedPerDivine = core.at("rates").value("exalted", 0.0);
        std::map<std::string, std::string> names;           // the exchange pages name their lines apart
        if (answer.contains("items"))
            for (const json& i : answer["items"]) {
                try { names[i.at("id").get<std::string>()] = i.at("name").get<std::string>(); } catch (const json::exception&) {}
            }
        size_t good = 0, bad = 0;
        const auto read = [&](const json& line) {
            if (!line.is_object() || !line.contains("primaryValue") || !line["primaryValue"].is_number()) return;
            if (line.value("corrupted", false)) return;
            TrendEntry e;
            if (line.contains("id") && line["id"].is_string()) {
                e.tag = line["id"].get<std::string>();
                e.name = names[e.tag];
            } else {
                e.name = line.value("name", "");
                e.base = line.value("baseType", "");
            }
            e.listings = line.value("listingCount", 0);
            e.trend.status = Trend::Status::Found;
            e.trend.divines = line["primaryValue"].get<double>();
            for (const char* key : { "sparkline", "sparkLine" }) {
                if (!line.contains(key) || !line[key].is_object()) continue;
                const json& s = line[key];
                if (s.contains("totalChange") && s["totalChange"].is_number()) e.trend.change = s["totalChange"].get<double>();
                for (const json& p : s.value("data", json::array()))
                    if (p.is_number()) e.trend.points.push_back(p.get<float>());
            }
            entries.push_back(std::move(e));
        };
        for (const json& line : answer["lines"]) {
            try { read(line); ++good; } catch (const json::exception&) { ++bad; }   // one odd line must not hide the others
        }
        return good > 0 || bad == 0;
    } catch (const json::exception&) {
        return false;
    }
}

Trends::Page& Trends::Find(const std::string& league, const std::string& kind) {
    Page& page = m_pages[league + '\n' + kind];
    if (!page.loading && Clock::now() >= page.until) {
        page.loading = true;
        m_worker.Post([=, this] { Load(league, kind); });
    }
    return page;
}

Trend Trends::Get(const std::string& league, const std::string& kind, const std::string& tag, const std::string& name, const std::string& base) {
    Trend none;
    none.status = Trend::Status::None;
    if (league.empty() || kind.empty()) return none;
    std::lock_guard lock(m_mutex);
    const Page& page = Find(league, kind);
    const TrendEntry* best = nullptr;   // a unique can have several variants: the most listed one
    for (const TrendEntry& e : page.entries) {
        const bool match = !tag.empty() ? e.tag == tag : e.name == name && (base.empty() || e.base.empty() || e.base == base);
        if (match && (!best || e.listings > best->listings)) best = &e;
    }
    if (best) return best->trend;
    return page.loading ? Trend() : none;
}

TrendRates Trends::Rates(const std::string& league) {
    if (league.empty()) return {};
    std::lock_guard lock(m_mutex);
    return Find(league, "Currency").rates;
}

void Trends::Load(const std::string& league, const std::string& kind) {
    const std::string list = kind.starts_with("Unique") ? "stash/current/item" : "exchange/current";
    const std::string path = "/poe2/api/economy/" + list + "/overview?league=" + UrlEncode(league) + "&type=" + kind;
    HttpClient http(L"poe.ninja", m_worker.Stop());
    const HttpResponse r = http.Get(std::wstring(path.begin(), path.end()));
    std::vector<TrendEntry> entries;
    TrendRates rates;
    const bool good = r.ok && r.status == 200 && ParseTrends(r.body, entries, rates);
    std::lock_guard lock(m_mutex);
    Page& page = m_pages[league + '\n' + kind];
    page.loading = false;
    page.until = Clock::now() + (good ? std::chrono::minutes(60) : std::chrono::minutes(5));
    if (!good) return;   // what an earlier load brought stays
    page.entries = std::move(entries);
    page.rates = rates;
}
