#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace netpeek {

struct LocalDate {
    int year = 0;
    int month = 0;
    int day = 0;

    auto operator<=>(const LocalDate&) const = default;
};

LocalDate GetTodayLocalDate();
std::string FormatDateIso(LocalDate date);
std::optional<LocalDate> ParseDateIso(std::string_view text);

// Days since 1970-01-01 using Howard Hinnant's civil calendar algorithm.
int64_t DaysFromCivil(LocalDate date);

// ISO weekday: 1 = Monday ... 7 = Sunday.
int DayOfWeekIso(LocalDate date);

// True if `date` falls in [Monday of reference_today's week, reference_today].
bool IsSameIsoWeek(LocalDate date, LocalDate reference_today);

// True if `date` falls in [1st of reference_today's month, reference_today].
bool IsSameMonth(LocalDate date, LocalDate reference_today);

// Compact human-readable byte formatting (e.g. "0 B", "186 MB", "1.42 GB").
std::wstring FormatBytes(uint64_t bytes);

// Formats receive / transmit link speeds matching Windows Advanced Network Settings
// (e.g. "1000 / 1000 Mbps", "1201 / 864 Mbps", "10 / 10 Gbps").
std::wstring FormatLinkSpeed(uint64_t rx_bps, uint64_t tx_bps);

// Identifies virtual, VPN, TUN, container, loopback, or capture adapters by name.
bool IsVirtualAdapterName(std::wstring_view description, std::wstring_view alias);

std::wstring Utf8ToWide(std::string_view utf8);
std::string WideToUtf8(std::wstring_view wide);

} // namespace netpeek
