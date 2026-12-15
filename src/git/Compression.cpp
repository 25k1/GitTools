#include "git/Compression.hpp"

namespace git_tools {

std::optional<std::string> TextCodec::Pack(std::string_view raw) {
    if (raw.empty()) return std::nullopt;
    std::string  packed(PackBound(raw.size()), '\0');
    const size_t written = Compress(raw, packed);
    if (written == 0 || written >= raw.size()) return std::nullopt;
    packed.resize(written);
    packed.shrink_to_fit();
    return packed;
}

std::optional<std::string> TextCodec::Unpack(std::string_view packed, size_t rawSize) {
    std::string raw(rawSize, '\0');
    if (!Decompress(packed, raw)) return std::nullopt;
    return raw;
}

}
