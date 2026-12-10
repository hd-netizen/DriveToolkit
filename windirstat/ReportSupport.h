// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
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
