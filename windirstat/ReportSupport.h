// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace DriveToolkit
{
inline std::string CsvField(std::string_view value)
{
    std::string result(1, '"');
    for (const char c : value)
    {
        if (c == '"') result += '"';
        result += c;
    }
    return result + '"';
}

inline std::string JsonString(std::string_view value)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string result(1, '"');
    for (const unsigned char c : value)
    {
        if (c == '"' || c == '\\') result += '\\';
        if (c < 32)
        {
            result += "\\u00";
            result += hex[c >> 4];
            result += hex[c & 15];
        }
        else result += static_cast<char>(c);
    }
    return result + '"';
}

// The first part retains the standard filename. Every CSV part repeats the header.
class ReportParts
{
public:
    ReportParts(const std::filesystem::path& directory, std::string name,
        std::uint64_t maxRows, std::string header = {})
        : m_directory(directory), m_name(std::move(name)), m_header(std::move(header)),
          m_limit(maxRows)
    {
        OpenNext();
    }

    void Write(std::string_view row)
    {
        if (m_rowsInPart == m_limit)
        {
            Finish();
            OpenNext();
        }
        m_stream << row << "\r\n";
        ++m_rowsInPart;
        ++m_rows;
    }

    void Finish() { m_stream.close(); }
    std::uint64_t Rows() const { return m_rows; }
    size_t Parts() const { return m_parts; }
    const std::string& Name() const { return m_name; }

private:
    void OpenNext()
    {
        ++m_parts;
        auto filename = m_name;
        if (m_parts > 1)
        {
            const auto number = std::to_string(m_parts);
            filename.insert(filename.rfind('.'), "_part" + std::string(number.size() < 3 ? 3 - number.size() : 0, '0') + number);
        }
        m_stream.exceptions(std::ios::badbit | std::ios::failbit);
        m_stream.open(m_directory / filename, std::ios::binary | std::ios::noreplace);
        if (!m_header.empty()) m_stream << m_header << "\r\n";
        m_rowsInPart = 0;
    }

    std::filesystem::path m_directory;
    std::string m_name;
    std::string m_header;
    std::uint64_t m_limit;
    std::ofstream m_stream;
    std::uint64_t m_rows = 0;
    std::uint64_t m_rowsInPart = 0;
    size_t m_parts = 0;
};

// Photo Cleaner's round-to-even percentage and clamp, including one photo left in each folder.
inline size_t PhotoSampleSize(size_t count, unsigned percentage)
{
    if (count < 2) return 0;
    const size_t fractional = (count % 100) * percentage;
    size_t rounded = count / 100 * percentage + fractional / 100;
    if (fractional % 100 > 50 || (fractional % 100 == 50 && rounded % 2 != 0)) ++rounded;
    return std::clamp(rounded, size_t{1}, count - 1);
}

// Photo Cleaner used random.sample. A partial Fisher-Yates shuffle preserves its
// sampling without replacement. Implement the bounded draw explicitly for cross-build reproducibility.
inline std::vector<size_t> RandomSample(size_t count, size_t selected, std::uint64_t seed, std::string_view folder)
{
    for (const unsigned char byte : folder)
        seed = (seed ^ byte) * UINT64_C(1099511628211);
    std::mt19937_64 random(seed);
    std::vector<size_t> order(count);
    for (size_t i = 0; i < count; ++i) order[i] = i;
    for (size_t i = 0; i < selected; ++i)
    {
        const auto range = static_cast<std::uint64_t>(count - i);
        const auto threshold = (std::uint64_t{0} - range) % range;
        auto draw = random();
        while (draw < threshold) draw = random();
        std::swap(order[i], order[i + static_cast<size_t>(draw % range)]);
    }
    order.resize(selected);
    std::ranges::sort(order);
    return order;
}

inline std::vector<size_t> PhotoSample(size_t count, unsigned percentage, std::uint64_t seed, std::string_view folder)
{
    return RandomSample(count, PhotoSampleSize(count, percentage), seed, folder);
}

inline size_t AuditPercentage(size_t count, unsigned percentage)
{
    return count / 100 * percentage + ((count % 100) * percentage + 50) / 100;
}

enum class PhotoAuditKind { Other, Photo, Companion };

inline std::wstring FoldPhotoAuditName(std::wstring_view name)
{
    std::wstring folded(name);
    for (auto& ch : folded) ch = static_cast<wchar_t>(std::towlower(ch));
    return folded;
}

inline PhotoAuditKind ClassifyPhotoAuditFile(std::wstring_view name)
{
    const auto dot = name.find_last_of(L'.');
    if (dot == name.npos || dot == 0) return PhotoAuditKind::Other;
    const auto ext = FoldPhotoAuditName(name.substr(dot));
    constexpr std::wstring_view photos[]{L".jpg", L".jpeg", L".png", L".gif", L".bmp", L".tif", L".tiff",
        L".webp", L".heic", L".heif", L".avif", L".svg", L".dng", L".raw", L".cr2", L".cr3", L".nef",
        L".arw", L".raf", L".orf", L".rw2"};
    constexpr std::wstring_view companions[]{L".xmp", L".aae", L".mov"};
    if (std::ranges::find(photos, ext) != std::ranges::end(photos)) return PhotoAuditKind::Photo;
    if (std::ranges::find(companions, ext) != std::ranges::end(companions)) return PhotoAuditKind::Companion;
    return PhotoAuditKind::Other;
}

struct PhotoAuditFile
{
    std::wstring name;
    PhotoAuditKind kind;
    bool inScope;
};

// A same-folder, case-insensitive stem is the only automatic grouping key.
// Sidecars never create groups. A checked image can bring its companions in.
inline std::vector<std::vector<size_t>> GroupPhotoAuditFiles(std::span<const PhotoAuditFile> files, bool keepTogether)
{
    std::vector<std::vector<size_t>> groups;
    std::map<std::wstring, size_t> anchors;
    for (size_t i = 0; i < files.size(); ++i)
    {
        const auto& file = files[i];
        if (file.kind != PhotoAuditKind::Photo || !file.inScope) continue;
        if (!keepTogether) { groups.push_back({i}); continue; }
        const auto stem = FoldPhotoAuditName(std::wstring_view(file.name).substr(0, file.name.find_last_of(L'.')));
        if (anchors.try_emplace(stem, groups.size()).second) groups.push_back({i});
    }
    if (keepTogether)
        for (size_t i = 0; i < files.size(); ++i)
        {
            const auto& file = files[i];
            if (file.kind == PhotoAuditKind::Other) continue;
            const auto stem = FoldPhotoAuditName(std::wstring_view(file.name).substr(0, file.name.find_last_of(L'.')));
            auto group = anchors.find(stem);
            // Recognize conventional extension-preserving sidecars, e.g. photo.jpg.xmp.
            if (group == anchors.end() && file.kind == PhotoAuditKind::Companion && ClassifyPhotoAuditFile(stem) == PhotoAuditKind::Photo)
                group = anchors.find(stem.substr(0, stem.find_last_of(L'.')));
            if (group != anchors.end() && groups[group->second].front() != i) groups[group->second].push_back(i);
        }
    return groups;
}

inline std::vector<size_t> SelectPhotoAuditGroups(const std::vector<bool>& always, unsigned percentage, std::string_view scope)
{
    std::vector<size_t> result, eligible;
    for (size_t i = 0; i < always.size(); ++i)
        (always[i] ? result : eligible).push_back(i);
    const auto target = percentage == 0 || always.empty() ? size_t{0} :
        std::max(size_t{1}, AuditPercentage(always.size(), std::min(percentage, 100u)));
    if (target > result.size())
        for (const auto index : RandomSample(eligible.size(), target - result.size(), 0, scope))
            result.push_back(eligible[index]);
    std::ranges::sort(result);
    return result;
}

inline std::vector<size_t> SystematicSample(size_t count, size_t selected, std::uint64_t seed)
{
    std::vector<size_t> result;
    if (selected == 0) return result;
    result.reserve(selected);
    auto position = static_cast<size_t>(seed % count);
    for (size_t i = 0; i < count; ++i)
    {
        if (position < count - selected) position += selected;
        else
        {
            position -= count - selected;
            result.push_back(i);
        }
    }
    return result;
}

}
