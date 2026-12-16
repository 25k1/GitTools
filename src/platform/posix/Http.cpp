#include "forge/Http.hpp"

#include "util/Encoding.hpp"

#include <curl/curl.h>

#include <memory>
#include <string>

namespace git_tools {

namespace {

struct EasyDeleter {
    void operator()(CURL* easy) const { curl_easy_cleanup(easy); }
};

struct ListDeleter {
    void operator()(curl_slist* list) const { curl_slist_free_all(list); }
};

size_t Append(char* data, size_t size, size_t count, void* target) {
    static_cast<std::string*>(target)->append(data, size * count);
    return size * count;
}

int Progress(void* cancel, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return cancel && static_cast<ProcessCanceller*>(cancel)->Cancelled() ? 1 : 0;
}

bool GlobalInit() {
    static const bool ok = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    return ok;
}

}

GitResult<HttpResponse> HttpSend(const HttpRequest& request, ProcessCanceller* cancel) {
    if (!GlobalInit()) return std::unexpected(GitError{L"Failed to start libcurl."});
    const std::unique_ptr<CURL, EasyDeleter> easy(curl_easy_init());
    if (!easy) return std::unexpected(GitError{L"Failed to start libcurl."});
    CURL* const c = easy.get();

    const std::string url    = WideToUtf8(request.url);
    const std::string method = WideToUtf8(request.method);
    const std::string proxy  = WideToUtf8(request.proxy);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, request.followRedirects ? 1L : 0L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "gittools");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT,
                     static_cast<long>(request.timeoutSeconds));
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME,
                     static_cast<long>(request.timeoutSeconds));
    if (!proxy.empty()) curl_easy_setopt(c, CURLOPT_PROXY, proxy.c_str());

    if (method == "HEAD") {
        curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    } else if (method != "GET" || !request.body.empty()) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, request.body.data());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE,
                         static_cast<curl_off_t>(request.body.size()));
        if (method != "POST") curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method.c_str());
    }

    curl_slist* list = curl_slist_append(nullptr, "Expect:");
    for (const auto& [name, value] : request.headers) {
        if (list) list = curl_slist_append(list, (name + ": " + value).c_str());
    }
    const std::unique_ptr<curl_slist, ListDeleter> headers(list);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers.get());

    HttpResponse response;
    std::string  rawHeaders;
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &Append);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, &Append);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &rawHeaders);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, &Progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, cancel);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);

    char errors[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errors);
    const CURLcode code = curl_easy_perform(c);
    if (code == CURLE_ABORTED_BY_CALLBACK) {
        return std::unexpected(GitError{L"Cancelled."});
    }
    if (code != CURLE_OK) {
        const std::string text = errors[0] ? errors : curl_easy_strerror(code);
        return std::unexpected(
            GitError{L"Request to " + request.url + L" failed: " + Utf8ToWide(text)});
    }
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    response.status  = static_cast<int>(status);
    response.headers = ParseHeaderBlock(rawHeaders);
    return response;
}

}
