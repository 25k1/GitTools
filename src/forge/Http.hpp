#pragma once

#include "git/GitError.hpp"
#include "git/Process.hpp"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace git_tools {

using HttpHeaders = std::vector<std::pair<std::string, std::string>>;

struct HttpRequest {
    std::wstring method = L"GET";
    std::wstring url;
    HttpHeaders  headers;
    std::string  body;
    std::wstring proxy;
    int          timeoutSeconds  = 30;
    bool         followRedirects = true;
};

struct HttpResponse {
    int         status = 0;
    HttpHeaders headers;
    std::string body;

    [[nodiscard]] std::string Header(std::string_view name) const;
    [[nodiscard]] bool        Ok() const { return status >= 200 && status < 300; }
};

[[nodiscard]] GitResult<HttpResponse> HttpSend(const HttpRequest& request,
                                               ProcessCanceller*  cancel = nullptr);

[[nodiscard]] HttpHeaders ParseHeaderBlock(std::string_view raw);

[[nodiscard]] std::string NextPageUrl(std::string_view link);

[[nodiscard]] std::string Base64(std::string_view bytes);

}
