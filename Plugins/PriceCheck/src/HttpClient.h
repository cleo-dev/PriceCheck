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
    // With a `session` every request carries that login of the trade site, as its own pages send it.
    HttpClient(const wchar_t* host, HANDLE stop, const std::string& session = {});
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    void SetReferer(const std::wstring& path) { m_referer = path; }   // the page the login's requests come from

    HttpResponse Get(const std::wstring& path) { return Request(L"GET", path, {}); }
    HttpResponse Post(const std::wstring& path, const std::string& json) { return Request(L"POST", path, json); }

private:
    HttpResponse Request(const wchar_t* method, const std::wstring& path, const std::string& json);

    HANDLE    m_stop;
    std::wstring m_login;                        // the headers of the session; empty without one
    std::wstring m_host, m_referer = L"/trade2";
    HINTERNET m_session = nullptr;
    HINTERNET m_connection = nullptr;
};
