// Searches the trade site on a thread of its own. The UI thread hands it work and reads snapshots;
// it never waits for it.
#pragma once

#include "HttpClient.h"
#include "RateLimiter.h"
#include "Worker.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct ListedMod { std::string text, type, tier; };   // type "" = a plain modifier; tier "P5"

struct Listing {
    std::string id;              // empty for a currency offer
    double amount = 0.0;         // for one item, or one unit of a currency
    std::string currency;        // the site's code: "divine"
    std::string account;
    std::string indexed;         // "2026-12-20T16:17:31Z"
    int  itemLevel = 0;
    int  quality = 0;
    int  stack = 1;              // of a currency offer: the seller's stock
    bool corrupted = false;
    bool online = false;
    bool instant = false;        // bought without the seller

    std::string name, base, rarity, icon;   // the item itself; empty for a currency offer
    std::vector<std::string> properties;
    std::vector<ListedMod> mods;
};

enum class SearchStatus { Idle, Searching, Done, Failed };
enum class SearchError { None, Network, Leagues /* the current one is not known */, RateLimited, Held /* by this program, to stay under the limits */, Blocked, Login, Rejected, Server };

struct SearchState {
    SearchStatus status = SearchStatus::Idle;
    SearchError  error = SearchError::None;
    std::string  detail;         // the site's own message, or an HTTP status
    std::string  queryId;
    std::string  league;         // the league searched
    std::string  query;          // what the site accepted
    int  total = 0;
    int  repairs = 0;            // what the site did not know and was searched without
    bool exchange = false;       // offers of a currency, not listings of an item
    bool loadingMore = false;
    std::vector<Listing> listings;
    std::vector<std::string> ids;    // every listing found (the site gives up to 100)
    size_t fetched = 0;              // how many of `ids` were asked for
    std::string key;                 // of the cache
    std::chrono::steady_clock::time_point retryAt{};   // not before

    bool HasMore() const { return status == SearchStatus::Done && fetched < ids.size(); }
};

class TradeService {
public:
    explicit TradeService(const std::filesystem::path& cache);   // a folder of its own files
    TradeService(const TradeService&) = delete;
    TradeService& operator=(const TradeService&) = delete;

    std::vector<std::string> Leagues() const;   // the current softcore league first; empty until known
    void RefreshLeagues();                      // asks for the list when the one known is old; cheap, does not wait

    // Each replaces a search that has not started yet. An empty league, or one that ended, is the
    // current softcore one. `fallback` is searched when the site does not know the item of `query`.
    void Search(const std::string& league, const std::string& query, const std::string& fallback = {});
    void Exchange(const std::string& league, const std::string& tag);   // offers of a currency
    void More();                                // the next listings of the search shown
    void Reset();                               // forgets the last search
    SearchState State() const;
    // Copies the state into `state` when it is not the one `seen` stands for: cheap on every frame.
    void Refresh(SearchState& state, unsigned& seen) const;

private:
    unsigned Begin();
    void Post(unsigned generation, std::function<void(HttpClient&)> job);
    void LoadLeagues();
    std::string ResolveLeague(const std::string& wanted);
    bool WaitForLeagues();                      // for the answer to RefreshLeagues; false when stopping
    void FailLeagues(SearchState& state, unsigned generation);
    bool Current(unsigned generation) const;    // not replaced by another search
    bool MayAsk(const RateLimiter& limiter, int patience, SearchState& state, unsigned generation);
    std::optional<HttpResponse> Ask(HttpClient& http, RateLimiter& limiter, const std::wstring& path, const std::string* body,
                                    int patience, SearchState& state, unsigned generation);
    bool Good(RateLimiter& limiter, const HttpResponse& r, SearchState& state, unsigned generation);
    void Fail(SearchState& state, SearchError error, unsigned generation);
    bool Fetch(HttpClient& http, SearchState& state, unsigned generation);
    bool FromCache(const std::string& key, unsigned generation);
    void RunSearch(HttpClient& http, const std::string& league, std::string query, const std::string& fallback, unsigned generation);
    void RunExchange(HttpClient& http, const std::string& league, const std::string& tag, unsigned generation);
    void Publish(const SearchState& state, unsigned generation);
    void LoadLimits();
    void SaveLimits() const;

    struct Cached { SearchState state; std::chrono::steady_clock::time_point until; };

    const std::filesystem::path m_leagueFile;   // the last list, for when the site gives none
    const std::filesystem::path m_limitFile;    // when requests were sent: the site counts on through a restart

    // The worker's own.
    RateLimiter m_searchLimit{ { { 5, 10 }, { 15, 60 }, { 30, 300 }, { 600, 21600 } } };
    RateLimiter m_fetchLimit{ { { 12, 4 }, { 16, 12 }, { 50, 300 }, { 1000, 21600 } } };
    RateLimiter m_exchangeLimit{ { { 5, 15 }, { 10, 90 }, { 30, 300 } } };
    std::chrono::steady_clock::time_point m_pausedUntil{};   // after a 403: nothing is sent
    std::unordered_map<std::string, Cached> m_cache;
    mutable std::mutex m_mutex;
    std::vector<std::string> m_leagues;
    std::chrono::steady_clock::time_point m_leaguesUntil{};   // no new request for the list before
    bool m_leaguesLoading = false;
    bool m_leaguesFresh = false;                // of this session, not of the file
    unsigned m_generation = 0;                  // moves with every search and Reset
    SearchState m_state;
    unsigned m_version = 1;                     // moves with every change of m_state

    Worker m_leagueWorker;                      // of its own: a slow poe.ninja holds no search
    Worker m_worker;                            // last: its jobs use everything above
};

// For URLs: everything but letters, digits and -_.~ as %XX.
std::string UrlEncode(const std::string& text);
// Of the site's list or poe.ninja's. The current softcore league first; empty when it is neither.
std::vector<std::string> ParseLeagues(const std::string& body);
// The answers of the trade site; false when the text is not the JSON expected.
bool ParseListings(const std::string& body, std::vector<Listing>& listings);
bool ParseOffers(const std::string& body, std::vector<Listing>& listings);
// Changes a refused query so that it can be sent again; false when the site's message names
// nothing that can be left out.
bool RepairQuery(std::string& query, const std::string& message, const std::string& fallback);
// `query` for the listings of one seller, all of them.
std::string SellerQuery(const std::string& query, const std::string& account);
// The end of a link to the site that shows a search: the query, packed as the site's own ids are.
std::string LinkId(const std::string& query);
