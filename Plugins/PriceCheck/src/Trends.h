// Prices of the last seven days from poe.ninja, for what it knows by name: currencies and uniques.
#pragma once

#include "Worker.h"

#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>

struct Trend {
    enum class Status { Loading, Found, None };
    Status status = Status::Loading;
    double divines = 0.0;               // the price now
    double change = 0.0;                // in percent over the week
    std::vector<float> points;          // the change on each day, in percent
};

struct TrendRates { double chaosPerDivine = 0.0, exaltedPerDivine = 0.0; };   // 0 = unknown

struct TrendEntry { std::string tag, name, base; Trend trend; int listings = 0; };

class Trends {
public:
    // `kind` is a poe.ninja type ("Currency", "UniqueWeapons"); an empty tag asks by name.
    Trend Get(const std::string& league, const std::string& kind, const std::string& tag, const std::string& name, const std::string& base);
    TrendRates Rates(const std::string& league);

private:
    struct Page {
        bool loading = false, good = false;
        std::chrono::steady_clock::time_point until{};
        std::vector<TrendEntry> entries;
        TrendRates rates;
    };
    Page& Find(const std::string& league, const std::string& kind);   // with the lock held; starts loading
    void Load(const std::string& league, const std::string& kind);

    std::mutex m_mutex;
    std::map<std::string, Page> m_pages;
    Worker m_worker;                    // last: its jobs use everything above
};

// The poe.ninja type of a unique's category, and of a currency by the trade site's group.
std::string UniqueKind(const std::string& category);
std::string CurrencyKind(const std::string& group);
bool ParseTrends(const std::string& body, std::vector<TrendEntry>& entries, TrendRates& rates);
