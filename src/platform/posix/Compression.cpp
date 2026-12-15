#include "git/Compression.hpp"

#include <zlib.h>

namespace git_tools {

TextCodec::~TextCodec() = default;

size_t TextCodec::PackBound(size_t rawSize) const {
    return compressBound(static_cast<uLong>(rawSize));
}

size_t TextCodec::Compress(std::string_view raw, std::string& out) {
    uLongf written = static_cast<uLongf>(out.size());
    if (compress2(reinterpret_cast<Bytef*>(out.data()), &written,
                  reinterpret_cast<const Bytef*>(raw.data()),
                  static_cast<uLong>(raw.size()), Z_BEST_SPEED) != Z_OK) {
        return 0;
    }
    return written;
}

bool TextCodec::Decompress(std::string_view packed, std::string& out) {
    uLongf written = static_cast<uLongf>(out.size());
    return uncompress(reinterpret_cast<Bytef*>(out.data()), &written,
                      reinterpret_cast<const Bytef*>(packed.data()),
                      static_cast<uLong>(packed.size())) == Z_OK &&
           written == out.size();
}

}
