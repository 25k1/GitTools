#include "git/Compression.hpp"

#include <windows.h>
#include <compressapi.h>

namespace git_tools {

namespace {

constexpr DWORD kAlgorithm = COMPRESS_ALGORITHM_XPRESS_HUFF;

}

TextCodec::~TextCodec() {
    if (compressor_) CloseCompressor(static_cast<COMPRESSOR_HANDLE>(compressor_));
    if (decompressor_) CloseDecompressor(static_cast<DECOMPRESSOR_HANDLE>(decompressor_));
}

size_t TextCodec::PackBound(size_t rawSize) const {
    return rawSize;
}

size_t TextCodec::Compress(std::string_view raw, std::string& out) {
    if (!compressor_) {
        COMPRESSOR_HANDLE handle = nullptr;
        if (!CreateCompressor(kAlgorithm, nullptr, &handle)) return 0;
        compressor_ = handle;
    }
    SIZE_T written = 0;
    if (!::Compress(static_cast<COMPRESSOR_HANDLE>(compressor_), raw.data(), raw.size(),
                    out.data(), out.size(), &written)) {
        return 0;
    }
    return written;
}

bool TextCodec::Decompress(std::string_view packed, std::string& out) {
    if (!decompressor_) {
        DECOMPRESSOR_HANDLE handle = nullptr;
        if (!CreateDecompressor(kAlgorithm, nullptr, &handle)) return false;
        decompressor_ = handle;
    }
    SIZE_T written = 0;
    return ::Decompress(static_cast<DECOMPRESSOR_HANDLE>(decompressor_), packed.data(),
                        packed.size(), out.data(), out.size(), &written) &&
           written == out.size();
}

}
