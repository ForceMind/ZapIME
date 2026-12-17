// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string>
#include <string_view>

namespace zapmarks {

inline constexpr std::wstring_view chineseForm(char ascii) {
    switch (ascii) {
        case ',': return L"，";
        case '.': return L"。";
        case '?': return L"？";
        case '!': return L"！";
        case ';': return L"；";
        case ':': return L"：";
        case '"': return L"“";
        case '\'': return L"‘";
        case '(': return L"（";
        case ')': return L"）";
        case '[': return L"【";
        case ']': return L"】";
        case '<': return L"《";
        case '>': return L"》";
        case '\\': return L"、";
        case '^': return L"……";
        case '_': return L"——";
        default: return {};
    }
}

inline constexpr bool hasChineseForm(char ascii) {
    return !chineseForm(ascii).empty();
}

inline constexpr bool digit(wchar_t c) { return c >= L'0' && c <= L'9'; }

inline constexpr bool latin(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

inline constexpr wchar_t lowerLatin(wchar_t c) {
    return c >= L'A' && c <= L'Z' ? c + (L'a' - L'A') : c;
}

inline bool startsWithIgnoreCase(std::wstring_view text, std::wstring_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (lowerLatin(text[i]) != prefix[i]) return false;
    }
    return true;
}

inline std::wstring_view asciiToken(std::wstring_view before) {
    size_t start = before.size();
    while (start > 0) {
        const auto c = before[start - 1];
        if (!latin(c) && !digit(c) && std::wstring_view(L".:/?@_~+%-=&#!;").find(c) == std::wstring_view::npos)
            break;
        --start;
    }
    return before.substr(start);
}

inline bool emailToken(std::wstring_view token) {
    const auto at = token.find(L'@');
    if (at == std::wstring_view::npos || at == 0 || token.find(L'@', at + 1) != std::wstring_view::npos)
        return false;
    for (auto c : token.substr(0, at)) {
        if (!latin(c) && !digit(c) && std::wstring_view(L"._+-%").find(c) == std::wstring_view::npos)
            return false;
    }
    for (auto c : token.substr(at + 1)) {
        if (!latin(c) && !digit(c) && c != L'-' && c != L'.') return false;
    }
    return true;
}

// Only the current token is considered. Ordinary ASCII words and pinyin
// followed by punctuation do not put the surrounding Chinese text in ASCII mode.
inline bool preserveAscii(char ascii, std::wstring_view before) {
    if (before.empty()) return false;
    if (ascii == '.' && digit(before.back())) return true;
    if (ascii != '.' && ascii != ':' && ascii != '?' && ascii != '_') return false;
    const auto token = asciiToken(before);
    if (ascii == '.' && token.size() == 3 && startsWithIgnoreCase(token, L"www")) return true;
    if (ascii == ':' &&
        ((token.size() == 4 && startsWithIgnoreCase(token, L"http")) ||
         (token.size() == 5 && startsWithIgnoreCase(token, L"https"))))
        return true;
    if (startsWithIgnoreCase(token, L"http://") || startsWithIgnoreCase(token, L"https://") ||
        startsWithIgnoreCase(token, L"www."))
        return true;
    return ascii == '.' && emailToken(token);
}

inline std::wstring translate(char ascii, std::wstring_view before) {
    const auto form = chineseForm(ascii);
    if (form.empty() || preserveAscii(ascii, before)) return {};
    if (ascii == '"' || ascii == '\'') {
        const auto open = form.front();
        const auto close = ascii == '"' ? L'”' : L'’';
        for (size_t i = before.size(); i > 0; --i) {
            const auto c = before[i - 1];
            if (c == open) return std::wstring(1, close);
            if (c == close) break;
        }
    }
    return std::wstring(form);
}

} // namespace zapmarks
