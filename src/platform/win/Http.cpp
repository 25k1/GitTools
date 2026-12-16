#include "forge/Http.hpp"

#include "platform/win/Handles.hpp"
#include "util/Encoding.hpp"

#include <winhttp.h>

#include <string>
#include <vector>

namespace git_tools {

namespace {

struct InternetTraits {
    using Handle = HINTERNET;
    static Handle Invalid() noexcept { return nullptr; }
    static void   Close(Handle handle) noexcept { WinHttpCloseHandle(handle); }
};

using UniqueInternet = UniqueHandle<InternetTraits>;

std::wstring WinHttpErrorText(DWORD code) {
    LPWSTR      msg = nullptr;
    const DWORD n   = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE |
            FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        GetModuleHandleW(L"winhttp.dll"), code, 0, reinterpret_cast<LPWSTR>(&msg), 0,
        nullptr);
    std::wstring result = n > 0 && msg ? std::wstring(msg, n) : FormatLastError(code);
    if (msg) LocalFree(msg);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n')) {
        result.pop_back();
    }
    return result;
}

std::unexpected<GitError> Failure(const wchar_t* what) {
    return std::unexpected(
        GitError{std::wstring(what) + L": " + WinHttpErrorText(GetLastError())});
}

HINTERNET Session() {
    static const UniqueInternet session = [] {
        UniqueInternet handle(
            WinHttpOpen(L"gittools", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (handle) {
            DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(handle.Get(), WINHTTP_OPTION_DECOMPRESSION, &decompress,
                             sizeof(decompress));
        }
        return handle;
    }();
    return session.Get();
}

std::string RawHeaders(HINTERNET request) {
    DWORD size = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                        WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (size == 0) return {};
    std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF,
                             WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &size,
                             WINHTTP_NO_HEADER_INDEX)) {
        return {};
    }
    buffer.resize(size / sizeof(wchar_t));
    return WideToUtf8(buffer);
}

}

GitResult<HttpResponse> HttpSend(const HttpRequest& request, ProcessCanceller* cancel) {
    const HINTERNET session = Session();
    if (!session) return Failure(L"Failed to start WinHTTP");

    URL_COMPONENTS parts{};
    parts.dwStructSize      = sizeof(parts);
    parts.dwHostNameLength  = static_cast<DWORD>(-1);
    parts.dwUrlPathLength   = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(request.url.c_str(), 0, 0, &parts)) {
        return Failure((L"Invalid address " + request.url).c_str());
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) +
                              std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    const UniqueInternet connection(
        WinHttpConnect(session, host.c_str(), parts.nPort, 0));
    if (!connection) return Failure(L"Failed to connect");
    const UniqueInternet req(WinHttpOpenRequest(
        connection.Get(), request.method.c_str(), path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
    if (!req) return Failure(L"Failed to create the request");

    if (!request.proxy.empty()) {
        std::wstring       proxy = request.proxy;
        WINHTTP_PROXY_INFO info{};
        info.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
        info.lpszProxy    = proxy.data();
        WinHttpSetOption(req.Get(), WINHTTP_OPTION_PROXY, &info, sizeof(info));
    }
    if (!request.followRedirects) {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req.Get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy,
                         sizeof(policy));
    }
    const int timeout = request.timeoutSeconds * 1000;
    WinHttpSetTimeouts(req.Get(), timeout, timeout, timeout, timeout);

    std::wstring headers;
    for (const auto& [name, value] : request.headers) {
        headers += Utf8ToWide(name) + L": " + Utf8ToWide(value) + L"\r\n";
    }
    if (!headers.empty() && !WinHttpAddRequestHeaders(
                                req.Get(), headers.c_str(), static_cast<DWORD>(-1),
                                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
        return Failure(L"Failed to set request headers");
    }

    const DWORD bodySize = static_cast<DWORD>(request.body.size());
    LPVOID      body     = bodySize ? const_cast<char*>(request.body.data())
                                    : WINHTTP_NO_REQUEST_DATA;
    if (!WinHttpSendRequest(req.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, body, bodySize,
                            bodySize, 0) ||
        !WinHttpReceiveResponse(req.Get(), nullptr)) {
        return Failure((L"Request to " + host + L" failed").c_str());
    }

    HttpResponse response;
    DWORD        status = 0;
    DWORD        size   = sizeof(status);
    WinHttpQueryHeaders(req.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                        WINHTTP_NO_HEADER_INDEX);
    response.status  = static_cast<int>(status);
    response.headers = ParseHeaderBlock(RawHeaders(req.Get()));

    std::vector<char> chunk;
    for (;;) {
        if (cancel && cancel->Cancelled()) {
            return std::unexpected(GitError{L"Cancelled."});
        }
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(req.Get(), &available)) {
            return Failure(L"Failed to read the response");
        }
        if (available == 0) break;
        chunk.resize(available);
        DWORD read = 0;
        if (!WinHttpReadData(req.Get(), chunk.data(), available, &read)) {
            return Failure(L"Failed to read the response");
        }
        if (read == 0) break;
        response.body.append(chunk.data(), read);
    }
    return response;
}

}
