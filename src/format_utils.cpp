#include "format_utils.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <limits>

namespace netpeek {

namespace {

bool IsLeapYear(int year) {
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

int DaysInMonth(int year, int month) {
    static constexpr std::array<int, 12> kDays = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2 && IsLeapYear(year)) {
        return 29;
    }
    return kDays[static_cast<size_t>(month - 1)];
}

std::wstring ToLowerCopy(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    for (wchar_t ch : input) {
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return out;
}

std::wstring FormatSpeedValue(double val) {
    wchar_t buf[64]{};
    const double rounded = std::round(val);
    if (std::fabs(val - rounded) < 0.05) {
        std::swprintf(buf, std::size(buf), L"%.0f", rounded);
    } else if (val < 10.0) {
        std::swprintf(buf, std::size(buf), L"%.1f", val);
    } else {
        std::swprintf(buf, std::size(buf), L"%.0f", rounded);
    }
    return buf;
}

bool IsValidLinkSpeed(uint64_t bps) {
    // Windows uses ULLONG_MAX (~0ULL) or 0 when link speed is unknown.
    constexpr uint64_t kMaxPlausible = 100'000'000'000'000ULL; // 100 Tbps
    return bps > 0 && bps < kMaxPlausible;
}

} // namespace

LocalDate GetTodayLocalDate() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return LocalDate{
        static_cast<int>(st.wYear),
        static_cast<int>(st.wMonth),
        static_cast<int>(st.wDay),
    };
}

std::string FormatDateIso(LocalDate date) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", date.year, date.month, date.day);
    return buf;
}

std::optional<LocalDate> ParseDateIso(std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') {
        return std::nullopt;
    }
    auto parse_digits = [&](size_t pos, size_t count) -> std::optional<int> {
        int val = 0;
        for (size_t i = 0; i < count; ++i) {
            const char c = text[pos + i];
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            val = val * 10 + (c - '0');
        }
        return val;
    };

    const auto year = parse_digits(0, 4);
    const auto month = parse_digits(5, 2);
    const auto day = parse_digits(8, 2);
    if (!year || !month || !day) {
        return std::nullopt;
    }
    if (*year < 1970 || *year > 9999 || *month < 1 || *month > 12) {
        return std::nullopt;
    }
    if (*day < 1 || *day > DaysInMonth(*year, *month)) {
        return std::nullopt;
    }
    return LocalDate{*year, *month, *day};
}

int64_t DaysFromCivil(LocalDate date) {
    int64_t y = date.year;
    const unsigned m = static_cast<unsigned>(date.month);
    const unsigned d = static_cast<unsigned>(date.day);
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

int DayOfWeekIso(LocalDate date) {
    // 1970-01-01 was Thursday (ISO weekday 4).
    const int64_t days = DaysFromCivil(date);
    int64_t dow0 = (days + 3) % 7; // 0 = Monday .. 6 = Sunday
    if (dow0 < 0) {
        dow0 += 7;
    }
    return static_cast<int>(dow0) + 1;
}

bool IsSameIsoWeek(LocalDate date, LocalDate reference_today) {
    if (date > reference_today) {
        return false;
    }
    const int64_t ref_days = DaysFromCivil(reference_today);
    const int64_t monday_days = ref_days - static_cast<int64_t>(DayOfWeekIso(reference_today) - 1);
    const int64_t target_days = DaysFromCivil(date);
    return target_days >= monday_days && target_days <= ref_days;
}

bool IsSameMonth(LocalDate date, LocalDate reference_today) {
    return date.year == reference_today.year &&
           date.month == reference_today.month &&
           date.day <= reference_today.day;
}

std::wstring FormatBytes(uint64_t bytes) {
    static constexpr std::array<const wchar_t*, 5> kUnits = {
        L"B", L"KB", L"MB", L"GB", L"TB"
    };
    if (bytes < 1024ULL) {
        wchar_t buf[32]{};
        std::swprintf(buf, std::size(buf), L"%llu B", static_cast<unsigned long long>(bytes));
        return buf;
    }

    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < kUnits.size()) {
        value /= 1024.0;
        ++unit;
    }

    wchar_t buf[64]{};
    if (value < 10.0) {
        std::swprintf(buf, std::size(buf), L"%.2f %ls", value, kUnits[unit]);
    } else if (value < 100.0) {
        std::swprintf(buf, std::size(buf), L"%.1f %ls", value, kUnits[unit]);
    } else {
        std::swprintf(buf, std::size(buf), L"%.0f %ls", value, kUnits[unit]);
    }
    return buf;
}

std::wstring FormatLinkSpeed(uint64_t rx_bps, uint64_t tx_bps) {
    const bool rx_ok = IsValidLinkSpeed(rx_bps);
    const bool tx_ok = IsValidLinkSpeed(tx_bps);
    if (!rx_ok && !tx_ok) {
        return L"--";
    }

    const uint64_t max_bps = (std::max)(rx_ok ? rx_bps : 0ULL, tx_ok ? tx_bps : 0ULL);
    double divisor = 1.0;
    const wchar_t* unit = L"bps";
    if (max_bps >= 10'000'000'000ULL) {
        divisor = 1'000'000'000.0;
        unit = L"Gbps";
    } else if (max_bps >= 1'000'000ULL) {
        divisor = 1'000'000.0;
        unit = L"Mbps";
    } else if (max_bps >= 1'000ULL) {
        divisor = 1'000.0;
        unit = L"Kbps";
    }

    const std::wstring rx_str = rx_ok ? FormatSpeedValue(static_cast<double>(rx_bps) / divisor) : L"--";
    const std::wstring tx_str = tx_ok ? FormatSpeedValue(static_cast<double>(tx_bps) / divisor) : L"--";
    return rx_str + L" / " + tx_str + L" " + unit;
}

bool IsVirtualAdapterName(std::wstring_view description, std::wstring_view alias) {
    static constexpr std::array<std::wstring_view, 34> kBlockedTokens = {
        L"hyper-v",
        L"vethernet",
        L"vmware",
        L"virtualbox",
        L"vbox",
        L"virtual",
        L"wintun",
        L"tap-windows",
        L"tap-nordvpn",
        L"wireguard",
        L"tailscale",
        L"zerotier",
        L"clash",
        L"mihomo",
        L"sing-box",
        L"singbox",
        L"meta",
        L"openvpn",
        L"nordlynx",
        L"protonvpn",
        L"mullvad",
        L"anyconnect",
        L"fortinet",
        L"sangfor",
        L"easyconnect",
        L"radmin",
        L"hamachi",
        L"bluetooth",
        L"loopback",
        L"npcap",
        L"wan miniport",
        L"km-test",
        L"teredo",
        L"isatap",
    };

    const std::wstring desc_lower = ToLowerCopy(description);
    const std::wstring alias_lower = ToLowerCopy(alias);

    for (const auto token : kBlockedTokens) {
        if (desc_lower.find(token) != std::wstring::npos ||
            alias_lower.find(token) != std::wstring::npos) {
            return true;
        }
    }

    // Filter standalone WSL / Docker / TUN alias names without false-matching hardware names.
    if (alias_lower.find(L"wsl") != std::wstring::npos ||
        alias_lower.find(L"docker") != std::wstring::npos ||
        alias_lower == L"tun" ||
        alias_lower.starts_with(L"tun ") ||
        alias_lower.starts_with(L"utun")) {
        return true;
    }

    return false;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace netpeek
