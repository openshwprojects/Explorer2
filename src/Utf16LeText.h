#pragma once
// Utf16LeText.h - text as UTF-16LE bytes, the way Windows keeps a "Unicode" text file such as settings.ini.
//
// The profile functions (GetPrivateProfileStringW and the rest) read a file that starts with the byte-order mark
// FF FE as UTF-16LE. On Windows a std::wstring already holds UTF-16, so its memory could be written as it is. On
// Linux wchar_t is 4 bytes (UTF-32): the same copy put UTF-32 behind the UTF-16 mark, the reader then found a zero
// after every character and no key at all, and every setting fell back to its default at each start (forum #62).
//
// Header-only (neither build script has a file to add).
#include <cstdint>
#include <string_view>
#include <vector>

namespace Explorer2::Utf16Le {

// The text as UTF-16LE, after the byte-order mark FF FE when withBom. A code point above U+FFFF (one wchar_t only
// where wchar_t is 4 bytes) becomes a surrogate pair; a value that is no code point at all becomes U+FFFD. On
// Windows the bytes are exactly the string's own memory.
inline std::vector<uint8_t> Encode(std::wstring_view text, bool withBom) {
    std::vector<uint8_t> out;
    out.reserve((withBom ? 2u : 0u) + text.size() * 2u);
    if (withBom) {
        out.push_back(0xFF);
        out.push_back(0xFE);
    }
    auto unit = [&out](uint32_t u) {
        out.push_back(static_cast<uint8_t>(u & 0xFFu));
        out.push_back(static_cast<uint8_t>((u >> 8) & 0xFFu));
    };
    for (const wchar_t ch : text) {
        uint32_t cp = static_cast<uint32_t>(ch);
        if (cp <= 0xFFFFu) {
            unit(cp);                       // on Windows also each half of a surrogate pair, already in order
        } else if (cp <= 0x10FFFFu) {
            cp -= 0x10000u;
            unit(0xD800u + (cp >> 10));
            unit(0xDC00u + (cp & 0x3FFu));
        } else {
            unit(0xFFFDu);
        }
    }
    return out;
}

} // namespace Explorer2::Utf16Le
