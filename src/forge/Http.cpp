#include "forge/Http.hpp"

#include <algorithm>
#include <cctype>

namespace git_tools {

namespace {

std::string LowerAscii(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string_view TrimAscii(std::string_view text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

}

std::string HttpResponse::Header(std::string_view name) const {
    const std::string key = LowerAscii(name);
    for (const auto& [field, value] : headers) {
        if (field == key) return value;
    }
    return {};
}

HttpHeaders ParseHeaderBlock(std::string_view raw) {
    HttpHeaders headers;
    size_t      pos = 0;
    while (pos < raw.size()) {
        size_t eol = raw.find('\n', pos);
        if (eol == raw.npos) eol = raw.size();
        const std::string_view line = TrimAscii(raw.substr(pos, eol - pos));
        pos                         = eol + 1;
        if (line.starts_with("HTTP/")) {
            headers.clear();
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == line.npos || colon == 0) continue;
        headers.emplace_back(LowerAscii(TrimAscii(line.substr(0, colon))),
                             std::string(TrimAscii(line.substr(colon + 1))));
    }
    return headers;
}

std::string NextPageUrl(std::string_view link) {
    size_t pos = 0;
    while (pos < link.size()) {
        size_t end = link.find(',', pos);
        if (end == link.npos) end = link.size();
        const std::string_view part = link.substr(pos, end - pos);
        pos                         = end + 1;
        const size_t open           = part.find('<');
        const size_t close          = part.find('>', open);
        if (open == part.npos || close == part.npos) continue;
        std::string params = LowerAscii(part.substr(close + 1));
        std::erase(params, ' ');
        std::erase(params, '"');
        if (params.find(";rel=next") != params.npos) {
            return std::string(part.substr(open + 1, close - open - 1));
        }
    }
    return {};
}

std::string Base64(std::string_view bytes) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const size_t   left = bytes.size() - i;
        const unsigned b0   = static_cast<unsigned char>(bytes[i]);
        const unsigned b1   = left > 1 ? static_cast<unsigned char>(bytes[i + 1]) : 0;
        const unsigned b2   = left > 2 ? static_cast<unsigned char>(bytes[i + 2]) : 0;
        const unsigned n    = (b0 << 16) | (b1 << 8) | b2;
        out += kAlphabet[(n >> 18) & 63];
        out += kAlphabet[(n >> 12) & 63];
        out += left > 1 ? kAlphabet[(n >> 6) & 63] : '=';
        out += left > 2 ? kAlphabet[n & 63] : '=';
    }
    return out;
}

}
