#include "HttpClient.h"

#include <algorithm>

#pragma comment(lib, "winhttp.lib")

namespace {

constexpr size_t kMaxBody = 8 * 1024 * 1024;

// What the WinHTTP callback, on a thread of the system, tells the waiting thread.
struct Pending {
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);    // one step finished
    HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);    // no callback will follow
    DWORD  bytes = 0;
    bool   failed = false;
    ~Pending() { CloseHandle(event); CloseHandle(closed); }
};

void CALLBACK OnStatus(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length) {
    auto* pending = reinterpret_cast<Pending*>(context);
    if (!pending) return;
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        SetEvent(pending->closed);   // the waiting thread may free `pending` from here on
        return;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        pending->failed = true;
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
        pending->bytes = *static_cast<DWORD*>(info);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        pending->bytes = length;
        break;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        break;
    default:
        return;
    }
    SetEvent(pending->event);
}

std::string Narrow(std::wstring_view text) {
    std::string out;
    for (const wchar_t c : text) out += c < 0x80 ? static_cast<char>(c) : '?';
    return out;
}

std::map<std::string, std::string> ReadHeaders(HINTERNET request) {
    std::map<std::string, std::string> headers;
    DWORD size = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return headers;
    std::wstring raw(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &size,
                             WINHTTP_NO_HEADER_INDEX))
        return headers;
    const std::string text = Narrow(raw);
    for (size_t at = 0; at < text.size();) {
        const size_t end = (std::min)(text.find("\r\n", at), text.size());
        const std::string line = text.substr(at, end - at);
        if (const size_t colon = line.find(": "); colon != std::string::npos) {
            std::string name = line.substr(0, colon);
            for (char& c : name)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            headers[name] = line.substr(colon + 2);
        }
        at = end + 2;
    }
    return headers;
}

}  // namespace

HttpClient::HttpClient(const wchar_t* host, HANDLE stop, const std::string& session) : m_stop(stop), m_host(host) {
    if (!session.empty()) {
        m_login = L"\r\nCookie: POESESSID=" + std::wstring(session.begin(), session.end()) +
                  L"\r\nX-Requested-With: XMLHttpRequest\r\nOrigin: https://" + m_host;
    }
    m_session = WinHttpOpen(L"PoE2PriceCheck/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    if (!m_session) return;
    WinHttpSetTimeouts(m_session, 5000, 8000, 8000, 15000);
    DWORD decompression = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(m_session, WINHTTP_OPTION_DECOMPRESSION, &decompression, sizeof(decompression));
    m_connection = WinHttpConnect(m_session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
}

HttpClient::~HttpClient() {
    if (m_connection) WinHttpCloseHandle(m_connection);
    if (m_session) WinHttpCloseHandle(m_session);
}

HttpResponse HttpClient::Request(const wchar_t* method, const std::wstring& path, const std::string& json) {
    HttpResponse response;
    if (!m_connection) return response;
    HINTERNET request = WinHttpOpenRequest(m_connection, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) return response;

    if (!m_login.empty()) {   // the login goes to this host only, and only the one given
        DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES;
        if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off))) {
            WinHttpCloseHandle(request);
            return response;
        }
    }

    // Declared before the handle is closed below, and freed only after its last callback.
    Pending pending;
    std::string chunk;
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&pending);
    if (!WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ||
        WinHttpSetStatusCallback(request, OnStatus, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
                                 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        WinHttpCloseHandle(request);
        return response;
    }

    const auto finished = [&](BOOL started) {
        if (!started) return false;
        const HANDLE handles[] = { m_stop, pending.event };
        return WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1 && !pending.failed;
    };
    const auto run = [&] {
        const std::wstring headers = (json.empty() ? L"Accept: */*" : L"Accept: */*\r\nContent-Type: application/json") + m_login +
                                     (m_login.empty() ? std::wstring() : L"\r\nReferer: https://" + m_host + m_referer);
        const DWORD length = static_cast<DWORD>(json.size());
        if (!finished(WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1),
                                         json.empty() ? nullptr : const_cast<char*>(json.data()), length, length, context)))
            return false;
        if (!finished(WinHttpReceiveResponse(request, nullptr))) return false;
        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
            return false;
        response.status = static_cast<int>(status);
        response.headers = ReadHeaders(request);
        while (true) {
            if (!finished(WinHttpQueryDataAvailable(request, nullptr))) return false;
            if (pending.bytes == 0) return true;
            if (response.body.size() + pending.bytes > kMaxBody) return false;
            chunk.resize(pending.bytes);
            if (!finished(WinHttpReadData(request, chunk.data(), pending.bytes, nullptr))) return false;
            response.body.append(chunk, 0, pending.bytes);
        }
    };
    response.ok = run();

    // Closing cancels what is still under way; `pending` and `chunk` must outlive the last callback.
    WinHttpCloseHandle(request);
    WaitForSingleObject(pending.closed, INFINITE);
    return response;
}
