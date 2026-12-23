#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <charconv>
#include <iterator>
#include <optional>
#include <cctype>

#ifdef __GNUC__
#define PRINTF_FMT_ATTRIBUTE(fmt_idx, va_idx) __attribute__ ((format (printf, fmt_idx, va_idx)))
#else
#define PRINTF_FMT_ATTRIBUTE(fmt_idx, va_idx)
#endif

inline std::string_view ltrim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    return s;
}

inline std::string_view rtrim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

inline std::string_view trim(std::string_view s)
{
    return rtrim(ltrim(s));
}

// Strips one pair of surrounding double quotes. Doesn't trim, so quoted whitespace survives.
inline std::string_view unquote(std::string_view s)
{
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

inline std::pair<std::string_view, std::string_view> split_once_whitespace(std::string_view s)
{
    s = trim(s);
    const auto pos = s.find_first_of(" \t");
    if (pos == std::string_view::npos)
        return {s, {}};
    return {trim(s.substr(0, pos)), trim(s.substr(pos + 1))};
}

inline std::vector<std::string_view> string_split(std::string_view str, char delim = ' ')
{
    std::vector<std::string_view> output;
    size_t first = 0;

    while (first < str.size()) {
        const auto second = str.find_first_of(delim, first);

        if (first != second)
            output.emplace_back(str.substr(first, second - first));

        if (second == std::string_view::npos)
            break;

        first = second + 1;
    }

    return output;
}

// A whole decimal integer, nothing before or after it
inline std::optional<int> string_to_int(std::string_view s)
{
    int value = 0;
    const char* end = s.data() + s.size();
    if (const auto [ptr, ec] = std::from_chars(s.data(), end, value); !s.empty() && ec == std::errc{} && ptr == end) {
        return value;
    }
    return std::nullopt;
}

inline std::string string_to_lower(std::string_view str)
{
    std::string output;
    output.reserve(str.size());
    std::transform(str.begin(), str.end(), std::back_inserter(output), [](unsigned char ch) {
        return std::tolower(ch);
    });
    return output;
}

inline std::string string_to_upper(std::string_view str)
{
    std::string output;
    output.reserve(str.size());
    std::transform(str.begin(), str.end(), std::back_inserter(output), [](unsigned char ch) {
        return std::toupper(ch);
    });
    return output;
}

inline std::string string_capitalize(std::string_view str)
{
    std::string output{str};
    if (!output.empty()) {
        output[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(output[0])));
    }
    return output;
}

inline bool string_iequals(std::string_view left, std::string_view right)
{
    return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [](unsigned char a, unsigned char b) {
        return std::tolower(a) == std::tolower(b);
    });
}

// Negative, zero or positive as `left` sorts before, with or after `right`, ignoring case
inline int string_icompare(std::string_view left, std::string_view right)
{
    const size_t n = std::min(left.size(), right.size());
    for (size_t i = 0; i < n; ++i) {
        const int a = std::tolower(static_cast<unsigned char>(left[i]));
        const int b = std::tolower(static_cast<unsigned char>(right[i]));
        if (a != b) {
            return a < b ? -1 : 1;
        }
    }
    return left.size() == right.size() ? 0 : (left.size() < right.size() ? -1 : 1);
}

inline bool string_iless(std::string_view left, std::string_view right)
{
    return string_icompare(left, right) < 0;
}

inline bool string_starts_with(std::string_view str, std::string_view prefix)
{
    return str.starts_with(prefix);
}

inline bool string_istarts_with(std::string_view str, std::string_view prefix)
{
    return string_iequals(str.substr(0, prefix.size()), prefix);
}

inline bool string_ends_with(std::string_view str, std::string_view suffix)
{
    return str.ends_with(suffix);
}

inline bool string_iends_with(std::string_view str, std::string_view suffix)
{
    return str.size() >= suffix.size() && string_iequals(str.substr(str.size() - suffix.size()), suffix);
}

inline bool string_contains(std::string_view str, char ch)
{
    return str.find(ch) != std::string_view::npos;
}

inline bool string_contains(std::string_view str, std::string_view infix)
{
    return str.find(infix) != std::string_view::npos;
}

inline bool string_icontains(std::string_view str, std::string_view infix)
{
    std::string_view::iterator it = std::search(str.begin(), str.end(),
        infix.begin(), infix.end(),  [](unsigned char a, unsigned char b) {
        return std::tolower(a) == std::tolower(b);
    });
    return it != str.end();
}

// Every space-separated word of the query has to appear somewhere, in any order.
template<typename Fn>
bool all_words_match(std::string_view query, Fn&& word_matches)
{
    const std::vector<std::string_view> words = string_split(query);
    return !words.empty() && std::all_of(words.begin(), words.end(), word_matches);
}

inline std::string string_replace(const std::string_view& str, const std::string_view& search, const std::string_view& replacement)
{
    std::size_t pos = 0;
    std::string result{str};
    while (true) {
        pos = result.find(search, pos);
        if (pos == std::string::npos) {
            break;
        }
        result.replace(pos, search.size(), replacement);
        pos += replacement.size();
    }
    return result;
}

// Escapes control characters so the string logs on one line
inline std::string string_escape_control_chars(std::string_view str)
{
    constexpr std::string_view hex_digits = "0123456789ABCDEF";
    std::string result;
    result.reserve(str.size());
    for (const char c : str) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc == '\r') {
            result += "\\r";
        }
        else if (uc == '\n') {
            result += "\\n";
        }
        else if (uc < 0x20 || uc == 0x7F) {
            result += "\\x";
            result += hex_digits[uc >> 4];
            result += hex_digits[uc & 0xF];
        }
        else {
            result += c;
        }
    }
    return result;
}

inline std::string string_add_suffix_before_extension(std::string_view filename, std::string_view suffix)
{
    if (suffix.empty())
        return std::string{filename};

    const size_t dot = filename.rfind('.');
    if (dot == std::string_view::npos) {
        std::string out;
        out.reserve(filename.size() + suffix.size());
        out.append(filename);
        out.append(suffix);
        return out;
    }

    std::string out;
    out.reserve(filename.size() + suffix.size());
    out.append(filename.substr(0, dot));
    out.append(suffix);
    out.append(filename.substr(dot));
    return out;
}

inline std::string string_remove_suffix_before_extension(std::string_view filename, std::string_view suffix, bool case_sensitive = false)
{
    if (suffix.empty())
        return std::string{filename};

    const size_t dot = filename.rfind('.');
    const std::string_view stem = (dot == std::string_view::npos) ? filename : filename.substr(0, dot);
    const std::string_view ext  = (dot == std::string_view::npos) ? std::string_view{} : filename.substr(dot);

    if (stem.size() < suffix.size())
        return std::string{filename};

    const std::string_view tail = stem.substr(stem.size() - suffix.size());

    const bool match = case_sensitive ? (tail == suffix) : string_iequals(tail, suffix);
    if (!match)
        return std::string{filename};

    std::string out;
    out.reserve(filename.size());
    out.append(stem.substr(0, stem.size() - suffix.size()));
    out.append(ext);
    return out;
}

inline std::string string_remove_any_suffix_before_extension(
    std::string_view filename,
    std::initializer_list<std::string_view> suffixes,
    bool case_sensitive = false)
{
    for (const auto suffix : suffixes) {
        std::string candidate = string_remove_suffix_before_extension(filename, suffix, case_sensitive);
        if (candidate != filename) {
            return candidate;
        }
    }
    return std::string{filename};
}

inline bool string_has_suffix_before_extension(
    std::string_view filename,
    std::string_view suffix,
    bool case_sensitive = false)
{
    if (suffix.empty())
        return true;

    const size_t dot = filename.rfind('.');
    const std::string_view stem = (dot == std::string_view::npos) ? filename : filename.substr(0, dot);

    if (stem.size() < suffix.size())
        return false;

    const std::string_view tail = stem.substr(stem.size() - suffix.size());
    return case_sensitive ? (tail == suffix) : string_iequals(tail, suffix);
}

struct StringMatcher
{
private:
    std::string m_exact, m_prefix, m_infix, m_suffix;
    bool m_case_sensitive;

public:
    StringMatcher(bool case_sensitive = false) : m_case_sensitive(case_sensitive) {}

    StringMatcher& exact(const std::string& exact)
    {
        this->m_exact = exact;
        return *this;
    }

    StringMatcher& prefix(const std::string& prefix)
    {
        this->m_prefix = prefix;
        return *this;
    }

    StringMatcher& infix(const std::string& infix)
    {
        this->m_infix = infix;
        return *this;
    }

    StringMatcher& suffix(const std::string& suffix)
    {
        this->m_suffix = suffix;
        return *this;
    }

    bool operator()(std::string_view input) const
    {
        if (m_case_sensitive) {
            if (!m_exact.empty() && input != m_exact)
                return false;
            if (!m_prefix.empty() && !string_starts_with(input, m_prefix))
                return false;
            if (!m_infix.empty() && !string_contains(input, m_infix))
                return false;
            if (!m_suffix.empty() && !string_ends_with(input, m_suffix))
                return false;
        }
        else {
            if (!m_exact.empty() && !string_iequals(input, m_exact))
                return false;
            if (!m_prefix.empty() && !string_istarts_with(input, m_prefix))
                return false;
            if (!m_infix.empty() && !string_icontains(input, m_infix))
                return false;
            if (!m_suffix.empty() && !string_iends_with(input, m_suffix))
                return false;
        }
        return true;
    }
};

inline std::string_view get_filename_without_ext(std::string_view filename)
{
    auto dot_pos = filename.rfind('.');
    if (dot_pos == std::string_view::npos) {
        return filename;
    }
    return filename.substr(0, dot_pos);
}

inline std::string_view get_ext_from_filename(std::string_view filename)
{
    auto dot_pos = filename.rfind('.');
    if (dot_pos == std::string_view::npos) {
        return "";
    }
    return filename.substr(dot_pos + 1);
}

inline bool replace_ext_if(std::string& filename, std::string_view old_ext, std::string_view new_ext)
{
    auto ext = get_ext_from_filename(filename);
    if (!string_iequals(ext, old_ext)) return false;
    auto dot_pos = filename.rfind('.');
    if (dot_pos == std::string::npos) return false;
    filename.replace(dot_pos + 1, std::string::npos, new_ext);
    return true;
}

