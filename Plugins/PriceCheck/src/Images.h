// Pictures of items and currencies from the game's own image server, kept on disk.
#pragma once

#include "Worker.h"

#include "../../../POEFixer/imgui/imgui.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11ShaderResourceView;

struct Picture {
    ImTextureID texture{};
    float width = 0.0f, height = 0.0f;
};

class Images {
public:
    explicit Images(const std::filesystem::path& folder) : m_folder(folder) {}
    ~Images();                               // on the thread that draws, after the last frame with a picture
    Images(const Images&) = delete;
    Images& operator=(const Images&) = delete;

    // The picture scaled to fit a box of pixels; nullptr while it loads or when it cannot be had.
    // `url` is an address on the image server or its path; anything else is refused.
    const Picture* Get(const std::string& url, int maxWidth, int maxHeight, ID3D11Device* device);
    bool Failed(const std::string& url) const;
    void Retry();                            // forgets the failures; each is forgotten after some minutes anyway

private:
    enum class Stage { Loading, Decoded, Ready, Failed };
    struct Entry {
        Stage stage = Stage::Loading;
        int width = 0, height = 0;
        std::vector<unsigned char> pixels;   // RGBA, until the texture exists
        ID3D11ShaderResourceView* view = nullptr;
        Picture picture;
    };
    void Load(const std::string& path, const std::string& key, int maxWidth, int maxHeight);

    const std::filesystem::path m_folder;
    mutable std::mutex m_mutex;
    std::map<std::string, Entry> m_entries;  // by path and box; its elements stay in place
    std::map<std::string, std::chrono::steady_clock::time_point> m_failed;   // by path: when it is worth another try
    Worker m_worker;                         // last: its jobs use everything above
};

// The path on the image server of an address found in an answer; "" when it is another place.
std::string ImagePath(const std::string& url);
