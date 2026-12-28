#pragma once
#include "Common.h"
#include <map>

namespace miau {

struct HttpResponse {
    DWORD status = 0;
    std::string body;
    std::wstring contentType;
};

class HttpClient {
public:
    explicit HttpClient(std::wstring userAgent, const std::atomic<bool>* cancelled = nullptr,
                        const std::atomic<bool>* interrupted = nullptr);

    std::optional<HttpResponse> GetText(const std::wstring& url,
                                        DWORD timeoutMs,
                                        size_t maxBytes = 4 * 1024 * 1024,
                                        const std::vector<std::pair<std::wstring, std::wstring>>& headers = {}) const;

    bool Download(const std::wstring& url,
                  const std::filesystem::path& destination,
                  DWORD timeoutMs,
                  size_t maxBytes = 25 * 1024 * 1024,
                  const std::vector<std::pair<std::wstring, std::wstring>>& headers = {}) const;

    static std::string WideToUtf8(const std::wstring& value);
    std::optional<HttpResponse> GetResponse(const std::wstring& url,DWORD timeoutMs,
        size_t maxBytes,const std::vector<std::pair<std::wstring,std::wstring>>& headers={}) const {
        return Get(url,timeoutMs,maxBytes,headers);
    }
    static std::wstring Utf8ToWide(const std::string& value);
    static std::wstring UrlEncode(const std::wstring& value);

private:
    std::optional<HttpResponse> Get(const std::wstring& url,
                                    DWORD timeoutMs,
                                    size_t maxBytes,
                                    const std::vector<std::pair<std::wstring, std::wstring>>& headers) const;

    std::wstring userAgent_;
    const std::atomic<bool>* cancelled_ = nullptr;
    const std::atomic<bool>* interrupted_ = nullptr;
};

} // namespace miau
