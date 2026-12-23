// The player's login to the trade site (the POESESSID cookie), kept on disk encrypted for this
// Windows user. It is needed for one thing, the travel to a seller's hideout: see TradeService.
#pragma once

#include <filesystem>
#include <string>

// The value alone, of a pasted "POESESSID=..." too; empty when the text cannot be one.
std::string CleanSession(const std::string& pasted);

bool SaveSession(const std::filesystem::path& file, const std::string& session);   // an empty one deletes the file
std::string LoadSession(const std::filesystem::path& file);                        // empty when there is none
