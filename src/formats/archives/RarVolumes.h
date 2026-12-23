#pragma once
// RarVolumes.h - RAR archives in several parts: how the parts are named ("name.part1.rar", or "name.rar", "name.r00",
// "name.r01"), and the packed bytes of a file that goes on in the next part.
#include "../common/ArchiveFormatCommon.h"

#include <cwctype>
#include <span>

namespace Explorer2::Formats {

struct RarBytes {
    const uint8_t* data = nullptr;
    size_t size = 0;
};

// What a file is packed to: one piece in each part it reaches into
struct RarPacked {
    RarBytes first;
    std::vector<RarBytes> onward;

    size_t Size() const {
        size_t total = first.size;
        for (const RarBytes& piece : onward) total += piece.size;
        return total;
    }
    // In one piece; `store` holds it where it was not
    RarBytes Joined(std::vector<uint8_t>& store) const {
        if (onward.empty()) return first;
        store.clear();
        store.reserve(Size());
        store.insert(store.end(), first.data, first.data + first.size);
        for (const RarBytes& piece : onward) store.insert(store.end(), piece.data, piece.data + piece.size);
        return { store.data(), store.size() };
    }
};

// Adds the files of one more part: the first may be the rest of the last file of the part before
template <class File>
void AppendRarPart(std::vector<File>& files, std::vector<File>&& part) {
    auto from = part.begin();
    if (!files.empty() && !part.empty() && files.back().splitAfter && from->splitBefore) {
        File& whole = files.back();
        whole.packed.onward.push_back(from->packed.first);
        whole.splitAfter = from->splitAfter;
        whole.TakeEnd(*from);
        ++from;
    }
    files.insert(files.end(), std::make_move_iterator(from), std::make_move_iterator(part.end()));
}

// The name of a part, taken apart
struct RarPartName {
    std::wstring before, after;     // around the number
    size_t digits = 0;              // 0: the old names, .rar, .r00 ... .r99, .s00 ...
    int number = 0;                 // from 1, with the old names from 0

    static bool Parse(const std::wstring& path, RarPartName& out) {
        out = {};
        const size_t dot = path.find_last_of(L'.');
        if (dot == std::wstring::npos || dot == 0 || path.size() - dot != 4) return false;
        const auto digit = [&](size_t at) { return path[at] >= L'0' && path[at] <= L'9'; };
        size_t from = dot;
        while (from > 0 && digit(from - 1)) --from;
        if (dot > from && dot - from <= 6 && from >= 5 && PathUtils::ToLower(path.substr(from - 5, 5)) == L".part") {
            out.before = path.substr(0, from);
            out.after = path.substr(dot);
            out.digits = dot - from;
            out.number = static_cast<int>(std::wcstoul(path.substr(from, dot - from).c_str(), nullptr, 10));
            return true;
        }
        const wchar_t letter = path[dot + 1];
        const wchar_t lower = static_cast<wchar_t>(std::towlower(letter));
        out.before = path.substr(0, dot + 1);
        out.after = letter == lower ? L"rar" : L"RAR";
        if (PathUtils::ToLower(path.substr(dot)) == L".rar") return true;
        if (lower < L'r' || lower > L'z' || !digit(dot + 2) || !digit(dot + 3)) return false;
        out.number = 1 + (lower - L'r') * 100 + (path[dot + 2] - L'0') * 10 + (path[dot + 3] - L'0');
        return true;
    }

    int First() const { return digits > 0 ? 1 : 0; }

    // Empty where the names end
    std::wstring At(int n) const {
        if (n < First()) return {};
        if (digits > 0) {
            std::wstring s = std::to_wstring(n);
            if (s.size() < digits) s.insert(0, digits - s.size(), L'0');
            return before + s + after;
        }
        if (n == 0) return before + after;
        if (n > 900) return {};
        const wchar_t letter = static_cast<wchar_t>(after[0] + (n - 1) / 100);
        return before + letter + static_cast<wchar_t>(L'0' + (n - 1) / 10 % 10) + static_cast<wchar_t>(L'0' + (n - 1) % 10);
    }
};

} // namespace Explorer2::Formats
