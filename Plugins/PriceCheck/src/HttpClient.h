// HTTPS requests to one host over WinHTTP. A request waits on the calling thread and ends early
// when the stop event is set, so the plugin can be switched off while the site is slow.
#pragma once

#include <Windows.h>
#include <winhttp.h>

#include <map>
#include <string>

struct HttpResponse {
    bool ok = false;                             // an answer arrived, with any status
    int  status = 0;
    std::string body;
    std::map<std::string, std::string> headers;  // names in lower case
};

class HttpClient {
public:
    HttpClient(const wchar_t* host, HANDLE stop);
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    HttpResponse Get(const std::wstring& path) { return Request(L"GET", path, {}); }
    HttpResponse Post(const std::wstring& path, const std::string& json) { return Request(L"POST", path, json); }

private:
    HttpResponse Request(const wchar_t* method, const std::wstring& path, const std::string& json);

    HANDLE    m_stop;
    HINTERNET m_session = nullptr;
    HINTERNET m_connection = nullptr;
};
