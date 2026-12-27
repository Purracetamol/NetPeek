#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace netpeek {

enum class AdapterKind {
    Unknown,
    Ethernet,
    WiFi,
    Cellular,
};

struct PhysicalCounterSample {
    uint64_t luid = 0;
    uint64_t rx_octets = 0;
    uint64_t tx_octets = 0;
};

struct ActiveAdapterInfo {
    bool connected = false;
    AdapterKind kind = AdapterKind::Unknown;
    std::wstring friendly_name;
    std::wstring description;
    std::wstring wifi_ssid;
    std::wstring wifi_standard;
    std::wstring wifi_band;
    int wifi_signal_percent = -1;
    uint64_t rx_link_bps = 0;
    uint64_t tx_link_bps = 0;
    std::wstring ipv4;
    std::wstring ipv6;
    std::wstring gateway;
    std::wstring dns_servers;
};

// Queries cumulative 64-bit byte counters for all physical network adapters.
std::vector<PhysicalCounterSample> QueryPhysicalAdapterCounters();

// Queries details of the current primary active physical network adapter
// (automatically looking past VPN/TUN/WSL virtual default routes).
ActiveAdapterInfo QueryActivePhysicalAdapter();

} // namespace netpeek
