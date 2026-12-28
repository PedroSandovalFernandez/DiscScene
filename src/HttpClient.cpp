#include "HttpClient.h"
#include "Logger.h"
#include <winhttp.h>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace miau {
namespace {
struct InternetHandle {
    HINTERNET h = nullptr;
    ~InternetHandle() { if (h) WinHttpCloseHandle(h); }
    InternetHandle() = default;
    explicit InternetHandle(HINTERNET v) : h(v) {}
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
};

bool Is2xx(DWORD status) { return status >= 200 && status < 300; }

bool IsCancelled(const std::atomic<bool>* cancelled,const std::atomic<bool>* interrupted) {
    return (cancelled && cancelled->load()) || (interrupted && interrupted->load());
}

// The request context and read buffer outlive HANDLE_CLOSING, including cancellation.
struct AsyncRequest {
    HANDLE completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HINTERNET handle = nullptr;
    std::atomic<DWORD> status{0}, bytes{0}, error{0};
    char buffer[65536]{};
    ~AsyncRequest() {
        if (handle) {
            WinHttpCloseHandle(handle);
            WaitForSingleObject(closed, INFINITE);
        }
        if (completed) CloseHandle(completed);
        if (closed) CloseHandle(closed);
    }
    static void CALLBACK Callback(HINTERNET, DWORD_PTR context, DWORD code, void* info, DWORD size) {
        auto* self = reinterpret_cast<AsyncRequest*>(context);
        if (!self) return;
        if (code == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) { SetEvent(self->closed); return; }
        if (code == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
            self->error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
        } else if (code == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
            self->bytes = size;
        } else if (code != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE &&
                   code != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE) return;
        self->status = code;
        SetEvent(self->completed);
    }
    bool Wait(DWORD expected, ULONGLONG deadline, const std::atomic<bool>* cancelled,
              const std::atomic<bool>* interrupted) {
        while (!IsCancelled(cancelled, interrupted) && GetTickCount64() < deadline) {
            if (WaitForSingleObject(completed, 50) == WAIT_OBJECT_0) return status == expected;
        }
        error = IsCancelled(cancelled, interrupted) ? ERROR_CANCELLED : ERROR_TIMEOUT;
        return false;
    }
};
}

HttpClient::HttpClient(std::wstring userAgent, const std::atomic<bool>* cancelled,
                       const std::atomic<bool>* interrupted)
    : userAgent_(std::move(userAgent)), cancelled_(cancelled), interrupted_(interrupted) {}

std::string HttpClient::WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring HttpClient::Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), out.data(), size);
    return out;
}

std::wstring HttpClient::UrlEncode(const std::wstring& value) {
    const std::string utf8 = WideToUtf8(value);
    std::wostringstream out;
    out << std::uppercase << std::hex;
    for (unsigned char c : utf8) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) out << static_cast<wchar_t>(c);
        else {
            out << L'%' << std::setw(2) << std::setfill(L'0') << static_cast<int>(c);
        }
    }
    return out.str();
}

std::optional<HttpResponse> HttpClient::Get(const std::wstring& url,
                                            DWORD timeoutMs,
                                            size_t maxBytes,
                                            const std::vector<std::pair<std::wstring, std::wstring>>& headers) const {
    if (IsCancelled(cancelled_, interrupted_)) return std::nullopt;
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts)) return std::nullopt;

    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath ? parts.lpszUrlPath : L"", parts.dwUrlPathLength);
    if (parts.lpszExtraInfo && parts.dwExtraInfoLength) path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    InternetHandle session(WinHttpOpen(userAgent_.empty() ? L"DiscScene/0.2" : userAgent_.c_str(),
                                       WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!session.h) return std::nullopt;
    WinHttpSetTimeouts(session.h, static_cast<int>(timeoutMs), static_cast<int>(timeoutMs),
                       static_cast<int>(timeoutMs), static_cast<int>(timeoutMs));

    InternetHandle connection(WinHttpConnect(session.h, host.c_str(), parts.nPort, 0));
    if (!connection.h) return std::nullopt;

    const DWORD flags = (parts.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    AsyncRequest request;
    if (!request.completed || !request.closed) return std::nullopt;
    HINTERNET raw = WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr,
                                     WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!raw) return std::nullopt;
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&request);
    if (!WinHttpSetOption(raw, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ||
        WinHttpSetStatusCallback(raw, AsyncRequest::Callback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
            WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
        WinHttpCloseHandle(raw);
        return std::nullopt;
    }
    request.handle = raw;
    auto failed = [&]() -> std::optional<HttpResponse> {
        const DWORD error = request.error ? request.error.load() : GetLastError();
        if (host != L"127.0.0.1")
            Logger(ModuleDirectory() / L"DiscScene.log").Line(L"HTTP " + host + L" error=" + std::to_wstring(error));
        return std::nullopt;
    };

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(raw, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    for (const auto& [name, value] : headers) {
        const std::wstring line = name + L": " + value;
        WinHttpAddRequestHeaders(raw, line.c_str(), static_cast<DWORD>(-1L), WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    if (!WinHttpSendRequest(raw, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, context) ||
        !request.Wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline, cancelled_, interrupted_)) return failed();
    if (IsCancelled(cancelled_, interrupted_)) return std::nullopt;
    if (!WinHttpReceiveResponse(raw, nullptr) ||
        !request.Wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline, cancelled_, interrupted_)) return failed();
    if (IsCancelled(cancelled_, interrupted_)) return std::nullopt;

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(raw, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);

    wchar_t contentType[256]{};
    DWORD typeSize = sizeof(contentType);
    std::wstring type;
    if (WinHttpQueryHeaders(raw, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                            contentType, &typeSize, WINHTTP_NO_HEADER_INDEX)) {
        type.assign(contentType);
    }

    std::string body;
    body.reserve(std::min<size_t>(maxBytes, 512 * 1024));
    while (true) {
        if (!WinHttpReadData(raw, request.buffer, sizeof(request.buffer), nullptr) ||
            !request.Wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline, cancelled_, interrupted_)) return failed();
        if (IsCancelled(cancelled_, interrupted_)) return std::nullopt;
        const DWORD read = request.bytes;
        if (read == 0) break;
        if (body.size() + read > maxBytes) return std::nullopt;
        body.append(request.buffer, read);
    }
    if (host != L"127.0.0.1") // polled twice a second
        Logger(ModuleDirectory() / L"DiscScene.log").Line(L"HTTP " + host + L" status=" + std::to_wstring(status) + L" bytes=" + std::to_wstring(body.size()));

    return HttpResponse{status, std::move(body), std::move(type)};
}

std::optional<HttpResponse> HttpClient::GetText(const std::wstring& url,
                                                DWORD timeoutMs,
                                                size_t maxBytes,
                                                const std::vector<std::pair<std::wstring, std::wstring>>& headers) const {
    auto r = Get(url, timeoutMs, maxBytes, headers);
    if (!r || !Is2xx(r->status)) return std::nullopt;
    return r;
}

bool HttpClient::Download(const std::wstring& url,
                          const std::filesystem::path& destination,
                          DWORD timeoutMs,
                          size_t maxBytes,
                          const std::vector<std::pair<std::wstring, std::wstring>>& headers) const {
    auto r = Get(url, timeoutMs, maxBytes, headers);
    if (!r || !Is2xx(r->status) || r->body.empty()) return false;
    if (IsCancelled(cancelled_, interrupted_)) return false;

    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    const auto tmp = destination.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) +
        L"." + std::to_wstring(GetCurrentThreadId()) + L".miau.tmp";
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove(path, error); }
    } cleanup{tmp};
    {
        std::ofstream file(std::filesystem::path(tmp), std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file.write(r->body.data(), static_cast<std::streamsize>(r->body.size()));
        if (!file) return false;
    }
    // Reject HTML/error bodies and damaged images before publishing any file.
    {
        Gdiplus::Bitmap bitmap(tmp.c_str());
        if (bitmap.GetLastStatus() != Gdiplus::Ok || !bitmap.GetWidth() || !bitmap.GetHeight() ||
            static_cast<uint64_t>(bitmap.GetWidth()) * bitmap.GetHeight() > 64000000) return false;
        std::unique_ptr<Gdiplus::Bitmap> decoded(bitmap.Clone(0, 0, bitmap.GetWidth(), bitmap.GetHeight(), PixelFormat32bppARGB));
        if (!decoded || decoded->GetLastStatus() != Gdiplus::Ok) return false;
    }
    if (IsCancelled(cancelled_, interrupted_)) return false;
    // No REPLACE_EXISTING: an artwork file created during the request wins.
    return MoveFileExW(tmp.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
}

} // namespace miau
