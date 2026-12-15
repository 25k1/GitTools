#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace git_tools {

class TextCodec {
public:
    TextCodec() = default;
    ~TextCodec();

    TextCodec(const TextCodec&)            = delete;
    TextCodec& operator=(const TextCodec&) = delete;

    std::optional<std::string> Pack(std::string_view raw);
    std::optional<std::string> Unpack(std::string_view packed, size_t rawSize);

private:
    size_t PackBound(size_t rawSize) const;
    size_t Compress(std::string_view raw, std::string& out);
    bool   Decompress(std::string_view packed, std::string& out);

    void* compressor_   = nullptr;
    void* decompressor_ = nullptr;
};

}
