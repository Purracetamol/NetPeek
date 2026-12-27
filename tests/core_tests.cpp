#include "format_utils.h"
#include "net_info.h"
#include "traffic_store.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>

namespace {

int g_failures = 0;

void Expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define EXPECT(expr) Expect((expr), #expr, __LINE__)

void TestFormatBytes() {
    using netpeek::FormatBytes;
    EXPECT(FormatBytes(0) == L"0 B");
    EXPECT(FormatBytes(999) == L"999 B");
    EXPECT(FormatBytes(1024) == L"1.00 KB");
    EXPECT(FormatBytes(1536) == L"1.50 KB");
    EXPECT(FormatBytes(186ULL * 1024 * 1024) == L"186 MB");
    EXPECT(FormatBytes(1524713390ULL) == L"1.42 GB");
    EXPECT(FormatBytes(12800000000ULL) == L"11.9 GB");
}

void TestFormatLinkSpeed() {
    using netpeek::FormatLinkSpeed;
    EXPECT(FormatLinkSpeed(0, 0) == L"--");
    EXPECT(FormatLinkSpeed((std::numeric_limits<uint64_t>::max)(), (std::numeric_limits<uint64_t>::max)()) == L"--");
    EXPECT(FormatLinkSpeed(1'000'000'000ULL, 1'000'000'000ULL) == L"1000 / 1000 Mbps");
    EXPECT(FormatLinkSpeed(2'500'000'000ULL, 2'500'000'000ULL) == L"2500 / 2500 Mbps");
    EXPECT(FormatLinkSpeed(1'201'000'000ULL, 864'000'000ULL) == L"1201 / 864 Mbps");
    EXPECT(FormatLinkSpeed(10'000'000'000ULL, 10'000'000'000ULL) == L"10 / 10 Gbps");
    EXPECT(FormatLinkSpeed(1'000'000'000ULL, 0) == L"1000 / -- Mbps");
}

void TestVirtualAdapterFilter() {
    using netpeek::IsVirtualAdapterName;
    // Physical adapters must NOT be filtered
    EXPECT(!IsVirtualAdapterName(L"Intel(R) Wi-Fi 6E AX211 160MHz", L"WLAN"));
    EXPECT(!IsVirtualAdapterName(L"Realtek PCIe 2.5GbE Family Controller", L"以太网"));
    EXPECT(!IsVirtualAdapterName(L"MediaTek Wi-Fi 7 MT7925 Wireless LAN Card", L"Wi-Fi"));
    EXPECT(!IsVirtualAdapterName(L"USB Gigabit Ethernet Adapter", L"以太网 2"));

    // Virtual / VPN / TUN / Container adapters MUST be filtered
    EXPECT(IsVirtualAdapterName(L"Wintun Userspace Tunnel", L"Clash"));
    EXPECT(IsVirtualAdapterName(L"Hyper-V Virtual Ethernet Adapter", L"vEthernet (WSL)"));
    EXPECT(IsVirtualAdapterName(L"VMware Virtual Ethernet Adapter for VMnet8", L"VMnet8"));
    EXPECT(IsVirtualAdapterName(L"VirtualBox Host-Only Ethernet Adapter", L"VirtualBox"));
    EXPECT(IsVirtualAdapterName(L"WireGuard Tunnel", L"wg0"));
    EXPECT(IsVirtualAdapterName(L"Tailscale Tunnel", L"Tailscale"));
    EXPECT(IsVirtualAdapterName(L"Bluetooth Device (Personal Area Network)", L"蓝牙网络连接"));
    EXPECT(IsVirtualAdapterName(L"Microsoft Wi-Fi Direct Virtual Adapter", L"本地连接* 10"));
    EXPECT(IsVirtualAdapterName(L"Some Generic Tunnel", L"tun"));
}

void TestCalendarAndWeekMonth() {
    using namespace netpeek;
    const auto d = ParseDateIso("2026-12-27");
    EXPECT(d.has_value());
    EXPECT(d->year == 2026 && d->month == 12 && d->day == 27);
    EXPECT(FormatDateIso(*d) == "2026-12-27");
    EXPECT(!ParseDateIso("2026-02-29").has_value()); // 2026 is not a leap year
    EXPECT(ParseDateIso("2024-02-29").has_value());  // 2024 is a leap year
    EXPECT(!ParseDateIso("bad-date").has_value());

    // 2026-12-27 is Sunday (ISO weekday 7); Monday of that week is 2026-12-21
    const LocalDate sun{2026, 12, 27};
    EXPECT(DayOfWeekIso(sun) == 7);
    EXPECT(IsSameIsoWeek(LocalDate{2026, 12, 21}, sun));
    EXPECT(!IsSameIsoWeek(LocalDate{2026, 12, 20}, sun));
    EXPECT(!IsSameIsoWeek(LocalDate{2026, 12, 28}, sun));

    // Cross-year ISO week: 2027-01-01 is Friday (ISO weekday 5); Monday is 2026-12-28
    const LocalDate ny{2027, 1, 1};
    EXPECT(DayOfWeekIso(ny) == 5);
    EXPECT(IsSameIsoWeek(LocalDate{2026, 12, 28}, ny));
    EXPECT(!IsSameIsoWeek(LocalDate{2026, 12, 27}, ny));
    EXPECT(!IsSameMonth(LocalDate{2026, 12, 28}, ny));
    EXPECT(IsSameMonth(LocalDate{2027, 1, 1}, ny));
}

void TestTrafficStoreAndPersistence() {
    using namespace netpeek;
    const auto temp_dir = std::filesystem::temp_directory_path();
    const auto ledger = temp_dir / L"netpeek_unit_test_ledger.tsv";
    std::error_code ec;
    std::filesystem::remove(ledger, ec);

    {
        TrafficStore store(ledger);
        const LocalDate mon{2026, 12, 21};
        const LocalDate sun{2026, 12, 27};
        const LocalDate prev_month{2026, 11, 30};

        // Initial baseline at prev_month (should NOT add boot counters)
        store.IngestCounters(prev_month, {
            PhysicalCounterSample{101, 5000, 2000},
            PhysicalCounterSample{102, 1000, 500},
        });
        auto s0 = store.GetSummary(prev_month);
        EXPECT(s0.today.rx_bytes == 0 && s0.today.tx_bytes == 0);

        // Normal delta on prev_month
        store.IngestCounters(prev_month, {
            PhysicalCounterSample{101, 6000, 2500},
            PhysicalCounterSample{102, 1200, 600},
        });
        // Delta on Monday of target week
        store.IngestCounters(mon, {
            PhysicalCounterSample{101, 9000, 3500},
            PhysicalCounterSample{102, 1200, 600},
        });
        // Adapter 101 resets counter on Sunday (cur < prev -> delta = cur)
        store.IngestCounters(sun, {
            PhysicalCounterSample{101, 400, 100},
            PhysicalCounterSample{102, 1500, 700},
        });

        const auto sum = store.GetSummary(sun);
        // Today (sun): rx = 400 + 300 = 700, tx = 100 + 100 = 200
        EXPECT(sum.today.rx_bytes == 700);
        EXPECT(sum.today.tx_bytes == 200);
        // Week (mon + sun): rx = 3000 + 700 = 3700, tx = 1000 + 200 = 1200
        EXPECT(sum.week.rx_bytes == 3700);
        EXPECT(sum.week.tx_bytes == 1200);
        // Month (Dec only: mon + sun, excludes Nov 30): same as week
        EXPECT(sum.month.rx_bytes == 3700);
        EXPECT(sum.month.tx_bytes == 1200);

        EXPECT(store.IsDirty());
        EXPECT(store.SaveAtomic());
        EXPECT(!store.IsDirty());
    }

    // Reload from disk and verify round-trip integrity
    {
        TrafficStore reloaded(ledger);
        EXPECT(reloaded.Load());
        const auto sum = reloaded.GetSummary(LocalDate{2026, 12, 27});
        EXPECT(sum.today.rx_bytes == 700);
        EXPECT(sum.today.tx_bytes == 200);
        EXPECT(sum.week.rx_bytes == 3700);
        EXPECT(sum.month.tx_bytes == 1200);

        EXPECT(reloaded.ResetAllData());
        const auto empty_sum = reloaded.GetSummary(LocalDate{2026, 12, 27});
        EXPECT(empty_sum.month.Total() == 0);
    }

    std::filesystem::remove(ledger, ec);
}

void ProbeLiveAdapter() {
    const auto info = netpeek::QueryActivePhysicalAdapter();
    const auto counters = netpeek::QueryPhysicalAdapterCounters();
    std::printf("Live physical adapter count: %zu\n", counters.size());
    std::printf("Connected: %s\n", info.connected ? "yes" : "no");
    std::printf("FriendlyName: %s\n", netpeek::WideToUtf8(info.friendly_name).c_str());
    std::printf("Description: %s\n", netpeek::WideToUtf8(info.description).c_str());
    std::printf("LinkSpeed: %s\n", netpeek::WideToUtf8(netpeek::FormatLinkSpeed(info.rx_link_bps, info.tx_link_bps)).c_str());
    std::printf("WiFi SSID: %s | Std: %s | Band: %s | Signal: %d%%\n",
        netpeek::WideToUtf8(info.wifi_ssid).c_str(),
        netpeek::WideToUtf8(info.wifi_standard).c_str(),
        netpeek::WideToUtf8(info.wifi_band).c_str(),
        info.wifi_signal_percent);
    std::printf("IPv4: %s\n", netpeek::WideToUtf8(info.ipv4).c_str());
    std::printf("IPv6: %s\n", netpeek::WideToUtf8(info.ipv6).c_str());
    std::printf("Gateway: %s\n", netpeek::WideToUtf8(info.gateway).c_str());
    std::printf("DNS: %s\n", netpeek::WideToUtf8(info.dns_servers).c_str());
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--probe-live") == 0) {
        ProbeLiveAdapter();
        return 0;
    }

    TestFormatBytes();
    TestFormatLinkSpeed();
    TestVirtualAdapterFilter();
    TestCalendarAndWeekMonth();
    TestTrafficStoreAndPersistence();

    if (g_failures == 0) {
        std::printf("[PASS] All NetPeek core unit tests passed.\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] %d test assertion(s) failed.\n", g_failures);
    return 1;
}
