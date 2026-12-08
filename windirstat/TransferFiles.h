// DriveToolkit
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace DriveToolkit
{
inline constexpr std::string_view FilingListHeader = "DriveToolkit Filing List v1";

inline constexpr std::string_view FilingListFooter = "DriveToolkit Filing List End";

using TransferProgress = std::function<void(bool verifying, std::uint64_t done, std::uint64_t size)>;

struct TransferResult
{
    std::wstring outputFolder;
    std::wstring details;
    std::uint64_t copied = 0;
    std::uint64_t failed = 0;
    bool receiptComplete = false;
    std::wstring receiptPath;
    std::wstring retryListPath;
    bool retryListComplete = false;
    bool cancelled = false;
};

bool IsFilingListPath(std::wstring_view path);
std::string EncodeFilingPath(std::wstring_view path);
TransferResult CopySelection(const std::wstring& source, const std::wstring& destination,
    bool fromFilingList, const std::function<bool()>& cancelled, const TransferProgress& progress = {});
}
