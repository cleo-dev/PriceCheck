#include "TradeService.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cstdlib>

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr wchar_t kHost[] = L"www.pathofexile.com";
constexpr auto kCacheTime = std::chrono::minutes(5);
constexpr size_t kListings = 10;    // the most ids one fetch takes

std::wstring Widen(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }

const std::string& Header(const HttpResponse& r, const std::string& name) {
    static const std::string none;
    const auto it = r.headers.find(name);
    return it == r.headers.end() ? none : it->second;
}

void UpdateLimits(RateLimiter& limiter, const HttpResponse& r) {
    std::string limits, state;
    const std::string& rules = Header(r, "x-rate-limit-rules");   // "Ip" or "Account,Ip"
    for (size_t at = 0; at < rules.size();) {
        const size_t comma = (std::min)(rules.find(',', at), rules.size());
        std::string rule = rules.substr(at, comma - at);
        for (char& c : rule)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        limits += (limits.empty() ? "" : ",") + Header(r, "x-rate-limit-" + rule);
        state += (state.empty() ? "" : ",") + Header(r, "x-rate-limit-" + rule + "-state");
        at = comma + 1;
    }
    limiter.Update(limits, state, Clock::now());
    if (r.status == 429)
        limiter.Block(std::chrono::seconds((std::max)(10, std::atoi(Header(r, "retry-after").c_str()))), Clock::now());
}

// The error of an answer that is not a result; None for a good one.
SearchError Classify(const HttpResponse& r, std::string& detail) {
    if (!r.ok) return SearchError::Network;
    if (r.status == 200) return SearchError::None;
    detail = "HTTP " + std::to_string(r.status);
    const json body = json::parse(r.body, nullptr, false);
    if (body.is_object() && body.contains("error") && body["error"].is_object())
        detail = body["error"].value("message", detail);
    switch (r.status) {
    case 429: return SearchError::RateLimited;
    case 401: return SearchError::Login;
    case 403: return SearchError::Blocked;
    case 400: return SearchError::Rejected;
    default:  return SearchError::Server;
    }
}

}  // namespace

std::string UrlEncode(const std::string& text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto b = static_cast<unsigned char>(c);
        const bool plain = (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') ||
                           b == '-' || b == '_' || b == '.' || b == '~';
        if (plain) out += c;
        else { out += '%'; out += kHex[b >> 4]; out += kHex[b & 15]; }
    }
    return out;
}

bool ParseListings(const std::string& body, std::vector<Listing>& listings) {
    try {
        const json answer = json::parse(body);
        for (const json& entry : answer.at("result")) {
            if (!entry.is_object()) continue;    // sold since the search
            const json& listing = entry.at("listing");
            const json& item = entry.at("item");
            const auto price = listing.find("price");
            if (price == listing.end() || !price->is_object()) continue;
            Listing l;
            l.amount = price->at("amount").get<double>();
            l.currency = price->at("currency").get<std::string>();
            l.indexed = listing.value("indexed", "");
            l.instant = listing.contains("fee");
            const json account = listing.value("account", json::object());
            l.account = account.value("name", "");
            l.online = account.contains("online") && account["online"].is_object();
            l.itemLevel = item.value("ilvl", 0);
            l.stack = item.value("stackSize", 1);
            for (const json& property : item.value("properties", json::array()))   // "[Quality]": "+16%"
                if (property.value("name", "").find("Quality") != std::string::npos && !property["values"].empty())
                    l.quality = std::atoi(property["values"][0][0].get<std::string>().c_str());
            l.corrupted = item.value("corrupted", false);
            listings.push_back(std::move(l));
        }
        return true;
    } catch (const json::exception&) {
        return false;
    }
}

TradeService::TradeService(const std::filesystem::path& dataFolder) : m_dataFolder(dataFolder) {
    m_thread = std::thread([this] { Run(); });
}

TradeService::~TradeService() {
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_wake);
    CloseHandle(m_stop);
}

std::string TradeService::DataError() const {
    std::lock_guard lock(m_mutex);
    return m_dataError;
}

std::vector<std::string> TradeService::Leagues() const {
    std::lock_guard lock(m_mutex);
    return m_leagues;
}

SearchState TradeService::State() const {
    std::lock_guard lock(m_mutex);
    return m_state;
}

void TradeService::Search(const std::string& league, const std::string& query) {
    {
        std::lock_guard lock(m_mutex);
        m_jobLeague = league;
        m_jobQuery = query;
        m_hasJob = true;
        ++m_generation;
        m_state = SearchState();
        m_state.status = SearchStatus::Searching;
    }
    SetEvent(m_wake);
}

void TradeService::Reset() {
    std::lock_guard lock(m_mutex);
    m_hasJob = false;
    ++m_generation;
    m_state = SearchState();
}

void TradeService::Publish(const SearchState& state, unsigned generation) {
    std::lock_guard lock(m_mutex);
    if (generation == m_generation) m_state = state;
}

void TradeService::Run() {
    try {
        m_data.Load(m_dataFolder);
        m_dataReady.store(true, std::memory_order_release);
    } catch (const std::exception& e) {
        std::lock_guard lock(m_mutex);
        m_dataError = e.what();
    }

    HttpClient http(kHost, m_stop);
    LoadLeagues(http);
    const HANDLE handles[] = { m_stop, m_wake };
    while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        std::string league, query;
        unsigned generation = 0;
        {
            std::lock_guard lock(m_mutex);
            if (!m_hasJob) continue;
            m_hasJob = false;
            league = m_jobLeague;
            query = m_jobQuery;
            generation = m_generation;
        }
        // An exception must not leave the thread: it would end the host program.
        try {
            RunSearch(http, league, query, generation);
        } catch (const std::exception& e) {
            SearchState failed;
            failed.status = SearchStatus::Failed;
            failed.error = SearchError::Server;
            failed.detail = e.what();
            Publish(failed, generation);
        }
    }
}

void TradeService::LoadLeagues(HttpClient& http) {
    const HttpResponse r = http.Get(L"/api/trade2/data/leagues");
    if (!r.ok || r.status != 200) return;
    const json answer = json::parse(r.body, nullptr, false);
    if (!answer.is_object() || !answer.contains("result") || !answer["result"].is_array()) return;
    std::vector<std::string> leagues;
    for (const json& league : answer["result"])
        if (league.is_object() && league.value("realm", "") == "poe2") leagues.push_back(league.value("id", ""));
    std::lock_guard lock(m_mutex);
    m_leagues = std::move(leagues);
}

void TradeService::RunSearch(HttpClient& http, const std::string& wanted, const std::string& query, unsigned generation) {
    SearchState state;
    const auto fail = [&](SearchError error) {
        state.status = SearchStatus::Failed;
        state.error = error;
        Publish(state, generation);
    };
    // Sends now or fails with the time to come back: a check that waits minutes is of no use.
    const auto allowed = [&](RateLimiter& limiter) {
        const auto now = Clock::now();
        const auto wait = limiter.Wait(now);
        if (wait.count() > 0 && (wait.count() > 3 || WaitForSingleObject(m_stop, static_cast<DWORD>(wait.count() * 1000)) !=
                                                         WAIT_TIMEOUT)) {
            state.retryAt = now + wait;
            fail(SearchError::RateLimited);
            return false;
        }
        limiter.Sent(Clock::now());
        return true;
    };
    const auto good = [&](RateLimiter& limiter, const HttpResponse& r) {
        if (r.ok) UpdateLimits(limiter, r);
        const SearchError error = Classify(r, state.detail);
        if (error == SearchError::None) return true;
        const auto now = Clock::now();
        state.retryAt = now + limiter.Wait(now);
        fail(error);
        return false;
    };

    std::string league = wanted;
    if (league.empty()) {
        if (Leagues().empty()) LoadLeagues(http);
        const std::vector<std::string> leagues = Leagues();
        if (leagues.empty()) return fail(SearchError::Network);
        league = leagues.front();
    }
    state.league = league;

    const std::string key = league + '\n' + query;
    std::erase_if(m_cache, [now = Clock::now()](const auto& entry) { return entry.second.until <= now; });
    if (const auto it = m_cache.find(key); it != m_cache.end()) return Publish(it->second.state, generation);

    if (!allowed(m_searchLimit)) return;
    const HttpResponse search = http.Post(L"/api/trade2/search/poe2/" + Widen(UrlEncode(league)), query);
    if (!good(m_searchLimit, search)) return;
    const json answer = json::parse(search.body);
    state.queryId = answer.at("id").get<std::string>();
    std::string ids;
    size_t count = 0;
    for (const json& id : answer.at("result")) {
        if (count++ == kListings) break;
        ids += (ids.empty() ? "" : ",") + id.get<std::string>();
    }
    state.total = answer.value("total", static_cast<int>(count));

    if (!ids.empty()) {
        if (!allowed(m_fetchLimit)) return;
        const HttpResponse fetch = http.Get(L"/api/trade2/fetch/" + Widen(ids) + L"?query=" + Widen(UrlEncode(state.queryId)));
        if (!good(m_fetchLimit, fetch)) return;
        if (!ParseListings(fetch.body, state.listings)) {
            state.detail = "unexpected answer";
            return fail(SearchError::Server);
        }
    }
    state.status = SearchStatus::Done;
    m_cache[key] = { state, Clock::now() + kCacheTime };
    Publish(state, generation);
}
