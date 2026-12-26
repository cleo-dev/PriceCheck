// The item tables and what keeps them right without a new version of the plugin:
//   - the tables that came with the plugin, or newer ones from its repository;
//   - over them the trade site's own lists, which have a patch's modifiers on its first day.
// Of the game's languages beside English only the one in use is loaded and updated.
// Everything downloaded is checked before use and again at every start. A damaged file is deleted
// and the tables of the plugin serve until the next download.
#pragma once

#include "GameData.h"
#include "HttpClient.h"
#include "Worker.h"

#include <atomic>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

struct DataStatus {
    bool        working = false;     // looking for updates now
    std::string date;                // of the tables in use: "2026-12-22T20:10"
    std::string language = "en";     // the last one asked for whose loading ended, well or not
    std::time_t checked = 0;         // last complete check; 0 = never
    std::string problem;             // why the last check or the loading failed; "" = fine
    std::string newVersion;          // of the plugin, when there is one: "1.3.0"
    unsigned    generation = 0;      // moves when other tables came into use
};

class DataStore {
public:
    // `bundled` came with the plugin, `cache` is this class's own. Without `updates` nothing is
    // downloaded, unless there are no tables at all.
    DataStore(const std::filesystem::path& bundled, const std::filesystem::path& cache, std::string pluginVersion, bool updates,
              std::string language = "en");

    // The tables in use, or nullptr while they load or when there are none. They never change:
    // an update brings another object, so keep this one for as long as something points into it.
    std::shared_ptr<const GameData> Data() const;
    DataStatus Status() const;

    void SetUpdates(bool on) { m_updates = on; }
    void SetLanguage(const std::string& code);   // of the game: "ru"; Data() has it a moment later
    void CheckIfDue();               // cheap: call it at any time
    void CheckSoon();                // the trade site refused something: at most once an hour
    void Repair();                   // deletes everything downloaded and gets it again

private:
    void Load();
    std::string Language() const;
    void Check(bool force);
    std::string UpdateTables();      // each returns what went wrong, "" = nothing
    std::string UpdateOfficial();
    void UpdateVersion();
    void SetProblem(const std::string& problem);

    const std::filesystem::path m_bundled, m_cache;
    const std::string m_version;
    std::atomic<bool> m_updates;

    mutable std::mutex m_mutex;
    std::shared_ptr<const GameData> m_data;
    DataStatus m_status;
    std::time_t m_nextCheck = 0, m_lastAsked = 0;
    std::string m_language;
    int m_failures = 0;
    int m_wait = 0;                  // the worker's: seconds the sites asked to stay away

    Worker m_worker;                 // last: its jobs use everything above
};

// "1.10.0" is newer than "1.9.9"; false for texts that are no versions.
bool IsNewerVersion(const std::string& candidate, const std::string& current);
