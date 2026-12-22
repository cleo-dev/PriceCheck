// The worker thread: loads the game data and the leagues, parses copied items and searches the
// trade site. The UI thread hands it work and reads snapshots; it never waits for it.
#pragma once

#include "GameData.h"
#include "HttpClient.h"
#include "ItemParser.h"
#include "RateLimiter.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct Listing {
    double amount = 0.0;
    std::string currency;        // the site's code: "divine"
    std::string account;
    std::string indexed;         // "2026-12-20T16:17:31Z"
    int  itemLevel = 0;
    int  quality = 0;
    int  stack = 1;
    bool corrupted = false;
    bool online = false;
    bool instant = false;        // bought without the seller
};

enum class SearchStatus { Idle, Searching, Done, Failed };
enum class SearchError { None, Network, RateLimited, Blocked, Login, Rejected, Server };

struct SearchState {
    SearchStatus status = SearchStatus::Idle;
    SearchError  error = SearchError::None;
    std::string  detail;         // the site's own message, or an HTTP status
    std::string  queryId;
    std::string  league;         // the league searched
    int  total = 0;
    std::vector<Listing> listings;
    std::chrono::steady_clock::time_point retryAt{};   // for RateLimited
};

class TradeService {
public:
    explicit TradeService(const std::filesystem::path& dataFolder);
    ~TradeService();
    TradeService(const TradeService&) = delete;
    TradeService& operator=(const TradeService&) = delete;

    // The loaded tables, or nullptr while they load or after a failure (see DataError).
    const GameData* Data() const { return m_dataReady.load(std::memory_order_acquire) ? &m_data : nullptr; }
    std::string DataError() const;

    std::vector<std::string> Leagues() const;   // the current softcore league first; empty until known

    // Replaces a search that has not started yet. An empty league is the current softcore one.
    void Search(const std::string& league, const std::string& query);
    void Reset();                               // forgets the last search
    SearchState State() const;

private:
    void Run();
    void LoadLeagues(HttpClient& http);
    void RunSearch(HttpClient& http, const std::string& league, const std::string& query, unsigned generation);
    void Publish(const SearchState& state, unsigned generation);

    struct Cached { SearchState state; std::chrono::steady_clock::time_point until; };

    const std::filesystem::path m_dataFolder;
    GameData m_data;
    std::atomic<bool> m_dataReady{ false };

    // The worker's own.
    RateLimiter m_searchLimit{ { { 5, 10 }, { 15, 60 }, { 30, 300 } } };
    RateLimiter m_fetchLimit{ { { 12, 4 }, { 16, 12 }, { 50, 300 } } };
    std::unordered_map<std::string, Cached> m_cache;

    mutable std::mutex m_mutex;
    std::string m_dataError;
    std::vector<std::string> m_leagues;
    std::string m_jobLeague, m_jobQuery;
    bool m_hasJob = false;
    unsigned m_generation = 0;                  // moves with every Search / Reset
    SearchState m_state;

    HANDLE m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread m_thread;                       // last: starts when everything above exists
};

// For URLs: everything but letters, digits and -_.~ as %XX.
std::string UrlEncode(const std::string& text);
// The answers of the trade site; false when the text is not the JSON expected.
bool ParseListings(const std::string& body, std::vector<Listing>& listings);
