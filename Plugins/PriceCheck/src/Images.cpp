#include "Images.h"

#include "Files.h"
#include "HttpClient.h"

#include <d3d11.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <optional>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace {

using Clock = std::chrono::steady_clock;

constexpr wchar_t kHost[] = L"web.poecdn.com";

struct ComScope {
    const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); }
};

// PNG (or whatever Windows reads) -> RGBA pixels that fit the box.
bool Decode(const std::string& file, int maxWidth, int maxHeight, int& width, int& height, std::vector<unsigned char>& pixels) {
    const ComScope com;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(file.data())), static_cast<DWORD>(file.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0 || w > 4096 || h > 4096)
        return false;
    const double scale = (std::min)({ 1.0, static_cast<double>(maxWidth) / w, static_cast<double>(maxHeight) / h });
    width = (std::max)(1, static_cast<int>(w * scale + 0.5));
    height = (std::max)(1, static_cast<int>(h * scale + 0.5));
    // Premultiplied while it is scaled, so transparent pixels do not darken the edges.
    ComPtr<IWICFormatConverter> premultiplied;
    if (FAILED(factory->CreateFormatConverter(&premultiplied)) ||
        FAILED(premultiplied->Initialize(frame.Get(), GUID_WICPixelFormat32bppPRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
        FAILED(factory->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(premultiplied.Get(), static_cast<UINT>(width), static_cast<UINT>(height), WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    const UINT stride = static_cast<UINT>(width) * 4;
    pixels.resize(static_cast<size_t>(stride) * static_cast<size_t>(height));
    return SUCCEEDED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size()), pixels.data()));
}

ID3D11ShaderResourceView* Upload(ID3D11Device* device, int width, int height, const std::vector<unsigned char>& pixels) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = pixels.data();
    data.SysMemPitch = static_cast<UINT>(width) * 4;
    ComPtr<ID3D11Texture2D> texture;
    ID3D11ShaderResourceView* view = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) || FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)))
        return nullptr;
    return view;
}

}  // namespace

std::string ImagePath(const std::string& url) {
    constexpr std::string_view kServer = "https://web.poecdn.com";
    const std::string path = url.starts_with(kServer) ? url.substr(kServer.size()) : url;
    const bool good = path.starts_with("/gen/image/") && path.size() < 1000 && path.find("..") == std::string::npos &&
                      path.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/._-=%+") == std::string::npos;
    return good ? path : std::string();
}

Images::~Images() {
    for (auto& [key, entry] : m_entries)
        if (entry.view) entry.view->Release();
}

const Picture* Images::Get(const std::string& url, int maxWidth, int maxHeight, ID3D11Device* device) {
    const std::string path = ImagePath(url);
    if (path.empty() || !device) return nullptr;
    const std::string key = std::to_string(maxWidth) + "x" + std::to_string(maxHeight) + path;
    std::lock_guard lock(m_mutex);
    const auto [it, added] = m_entries.try_emplace(key);
    Entry& entry = it->second;
    const auto failed = m_failed.find(path);
    const bool again = entry.stage == Stage::Failed && (failed == m_failed.end() || failed->second <= Clock::now());
    if (again) entry.stage = Stage::Loading;
    if (added || again) m_worker.Post([=, this] { Load(path, key, maxWidth, maxHeight); });
    if (entry.stage == Stage::Decoded) {
        entry.view = Upload(device, entry.width, entry.height, entry.pixels);
        entry.pixels = {};
        entry.stage = entry.view ? Stage::Ready : Stage::Failed;
        if (!entry.view) m_failed[path] = Clock::now() + std::chrono::minutes(5);
        entry.picture = { reinterpret_cast<ImTextureID>(entry.view), static_cast<float>(entry.width), static_cast<float>(entry.height) };
    }
    return entry.stage == Stage::Ready ? &entry.picture : nullptr;
}

bool Images::Failed(const std::string& url) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_failed.find(ImagePath(url));
    return it != m_failed.end() && it->second > Clock::now();
}

void Images::Retry() {
    std::lock_guard lock(m_mutex);
    m_failed.clear();
    std::erase_if(m_entries, [](const auto& e) { return e.second.stage == Stage::Failed; });
}

void Images::Load(const std::string& path, const std::string& key, int maxWidth, int maxHeight) {
    const std::filesystem::path file = m_folder / (Sha256(path).substr(0, 32) + ".img");
    int width = 0, height = 0;
    std::vector<unsigned char> pixels;
    bool good = false, gone = false;
    if (const auto saved = ReadFile(file)) {
        good = Decode(*saved, maxWidth, maxHeight, width, height, pixels);
        std::error_code error;
        if (!good) std::filesystem::remove(file, error);   // damaged: get it again below
    }
    for (int attempt = 0; attempt < 2 && !good; ++attempt) {
        if (attempt && !m_worker.Sleep(1500)) return;
        HttpClient http(kHost, m_worker.Stop());
        const HttpResponse r = http.Get(std::wstring(path.begin(), path.end()));
        if (r.ok && r.status == 200) good = Decode(r.body, maxWidth, maxHeight, width, height, pixels);
        if (good) WriteFileSafely(file, r.body);
        else if (r.ok && r.status == 404) { gone = true; break; }
    }
    std::lock_guard lock(m_mutex);
    Entry& entry = m_entries[key];
    entry.stage = good ? Stage::Decoded : Stage::Failed;
    entry.width = width;
    entry.height = height;
    entry.pixels = std::move(pixels);
    if (good) m_failed.erase(path);
    else m_failed[path] = Clock::now() + (gone ? std::chrono::hours(24) : std::chrono::hours(0)) + std::chrono::minutes(5);
}
