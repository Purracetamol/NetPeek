#include "net_info.h"
#include "format_utils.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <wlanapi.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace netpeek {

namespace {

bool IsPhysicalIfRow(const MIB_IF_ROW2& row) {
    if (!row.InterfaceAndOperStatusFlags.HardwareInterface ||
        !row.InterfaceAndOperStatusFlags.ConnectorPresent ||
        row.InterfaceAndOperStatusFlags.FilterInterface) {
        return false;
    }

    switch (row.Type) {
    case IF_TYPE_ETHERNET_CSMACD:
    case IF_TYPE_IEEE80211:
    case IF_TYPE_WWANPP:
    case IF_TYPE_WWANPP2:
        break;
    default:
        return false;
    }

    if (IsVirtualAdapterName(row.Description, row.Alias)) {
        return false;
    }

    return true;
}

AdapterKind KindFromIfType(IFTYPE type) {
    switch (type) {
    case IF_TYPE_ETHERNET_CSMACD:
        return AdapterKind::Ethernet;
    case IF_TYPE_IEEE80211:
        return AdapterKind::WiFi;
    case IF_TYPE_WWANPP:
    case IF_TYPE_WWANPP2:
        return AdapterKind::Cellular;
    default:
        return AdapterKind::Unknown;
    }
}

std::wstring SockAddrToString(const SOCKADDR* addr) {
    if (!addr) {
        return {};
    }
    wchar_t buf[INET6_ADDRSTRLEN]{};
    if (addr->sa_family == AF_INET) {
        const auto* sin = reinterpret_cast<const sockaddr_in*>(addr);
        if (InetNtopW(AF_INET, &sin->sin_addr, buf, static_cast<size_t>(std::size(buf)))) {
            return buf;
        }
    } else if (addr->sa_family == AF_INET6) {
        const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(addr);
        if (InetNtopW(AF_INET6, &sin6->sin6_addr, buf, static_cast<size_t>(std::size(buf)))) {
            return buf;
        }
    }
    return {};
}

bool IsApipaIpv4(const sockaddr_in* sin) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&sin->sin_addr);
    return b[0] == 169 && b[1] == 254;
}

bool IsLinkLocalIpv6(const sockaddr_in6* sin6) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&sin6->sin6_addr);
    return b[0] == 0xfe && (b[1] & 0xc0) == 0x80;
}

bool IsWindowsDummyDnsIpv6(const sockaddr_in6* sin6) {
    // Windows emits fec0:0:0:ffff::1..3 when IPv6 DNS is unconfigured.
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&sin6->sin6_addr);
    return b[0] == 0xfe && b[1] == 0xc0 && b[2] == 0x00 && b[3] == 0x00 &&
           b[4] == 0x00 && b[5] == 0x00 && b[6] == 0xff && b[7] == 0xff;
}

std::wstring PhyTypeToLabel(DOT11_PHY_TYPE phy) {
    switch (static_cast<int>(phy)) {
    case 11: // dot11_phy_type_eht (Wi-Fi 7 / 802.11be)
        return L"Wi-Fi 7";
    case 10: // dot11_phy_type_he (Wi-Fi 6 / 802.11ax)
        return L"Wi-Fi 6";
    case 8:  // dot11_phy_type_vht (Wi-Fi 5 / 802.11ac)
        return L"Wi-Fi 5";
    case 7:  // dot11_phy_type_ht (Wi-Fi 4 / 802.11n)
        return L"Wi-Fi 4";
    case 6:
        return L"802.11g";
    case 5:
        return L"802.11b";
    case 4:
        return L"802.11a";
    default:
        return L"Wi-Fi";
    }
}

std::wstring BandFromFrequencyKhz(ULONG freq_khz) {
    if (freq_khz >= 2'400'000 && freq_khz <= 2'500'000) {
        return L"2.4 GHz";
    }
    if (freq_khz >= 4'900'000 && freq_khz < 5'925'000) {
        return L"5 GHz";
    }
    if (freq_khz >= 5'925'000 && freq_khz <= 7'200'000) {
        return L"6 GHz";
    }
    return {};
}

std::wstring BandFromChannel(ULONG ch) {
    if (ch >= 1 && ch <= 14) {
        return L"2.4 GHz";
    }
    if (ch >= 32 && ch <= 177) {
        return L"5 GHz";
    }
    return {};
}

// Dynamically loads wlanapi.dll so machines without WLAN AutoConfig still run cleanly.
void PopulateWiFiDetails(const GUID& interface_guid, ActiveAdapterInfo& info) {
    HMODULE wlan = LoadLibraryW(L"wlanapi.dll");
    if (!wlan) {
        return;
    }

    using WlanOpenHandleFn = DWORD(WINAPI*)(DWORD, PVOID, PDWORD, PHANDLE);
    using WlanCloseHandleFn = DWORD(WINAPI*)(HANDLE, PVOID);
    using WlanQueryInterfaceFn = DWORD(WINAPI*)(
        HANDLE, const GUID*, WLAN_INTF_OPCODE, PVOID, PDWORD, PVOID*, PWLAN_OPCODE_VALUE_TYPE);
    using WlanGetNetworkBssListFn = DWORD(WINAPI*)(
        HANDLE, const GUID*, const PDOT11_SSID, DOT11_BSS_TYPE, BOOL, PVOID, PWLAN_BSS_LIST*);
    using WlanFreeMemoryFn = VOID(WINAPI*)(PVOID);

    const auto pOpen = reinterpret_cast<WlanOpenHandleFn>(GetProcAddress(wlan, "WlanOpenHandle"));
    const auto pClose = reinterpret_cast<WlanCloseHandleFn>(GetProcAddress(wlan, "WlanCloseHandle"));
    const auto pQuery = reinterpret_cast<WlanQueryInterfaceFn>(GetProcAddress(wlan, "WlanQueryInterface"));
    const auto pBssList = reinterpret_cast<WlanGetNetworkBssListFn>(GetProcAddress(wlan, "WlanGetNetworkBssList"));
    const auto pFree = reinterpret_cast<WlanFreeMemoryFn>(GetProcAddress(wlan, "WlanFreeMemory"));

    if (!pOpen || !pClose || !pQuery || !pFree) {
        FreeLibrary(wlan);
        return;
    }

    DWORD negotiated = 0;
    HANDLE client = nullptr;
    if (pOpen(2, nullptr, &negotiated, &client) != ERROR_SUCCESS || !client) {
        FreeLibrary(wlan);
        return;
    }

    DWORD data_size = 0;
    PWLAN_CONNECTION_ATTRIBUTES conn = nullptr;
    WLAN_OPCODE_VALUE_TYPE value_type = wlan_opcode_value_type_invalid;
    if (pQuery(client, &interface_guid, wlan_intf_opcode_current_connection, nullptr,
               &data_size, reinterpret_cast<PVOID*>(&conn), &value_type) == ERROR_SUCCESS &&
        conn != nullptr) {
        const auto& assoc = conn->wlanAssociationAttributes;
        if (assoc.dot11Ssid.uSSIDLength > 0 && assoc.dot11Ssid.uSSIDLength <= DOT11_SSID_MAX_LENGTH) {
            std::string_view raw_ssid(
                reinterpret_cast<const char*>(assoc.dot11Ssid.ucSSID),
                assoc.dot11Ssid.uSSIDLength);
            info.wifi_ssid = Utf8ToWide(raw_ssid);
        }
        info.wifi_signal_percent = static_cast<int>(assoc.wlanSignalQuality);
        info.wifi_standard = PhyTypeToLabel(assoc.dot11PhyType);

        // Fallback link speed from WLAN association attributes (Kbps -> bps) if MIB reported 0.
        if (info.rx_link_bps == 0 && assoc.ulRxRate > 0) {
            info.rx_link_bps = static_cast<uint64_t>(assoc.ulRxRate) * 1000ULL;
        }
        if (info.tx_link_bps == 0 && assoc.ulTxRate > 0) {
            info.tx_link_bps = static_cast<uint64_t>(assoc.ulTxRate) * 1000ULL;
        }

        // Determine exact frequency band (2.4 / 5 / 6 GHz) from connected BSS entry.
        if (pBssList) {
            PWLAN_BSS_LIST bss_list = nullptr;
            DOT11_SSID ssid_copy = assoc.dot11Ssid;
            if (pBssList(client, &interface_guid, &ssid_copy, assoc.dot11BssType,
                         conn->wlanSecurityAttributes.bSecurityEnabled, nullptr, &bss_list) == ERROR_SUCCESS &&
                bss_list != nullptr) {
                for (DWORD i = 0; i < bss_list->dwNumberOfItems; ++i) {
                    const auto& entry = bss_list->wlanBssEntries[i];
                    if (std::memcmp(entry.dot11Bssid, assoc.dot11Bssid, sizeof(DOT11_MAC_ADDRESS)) == 0) {
                        info.wifi_band = BandFromFrequencyKhz(entry.ulChCenterFrequency);
                        break;
                    }
                }
                pFree(bss_list);
            }
        }

        // Fallback to channel number if BSS match did not return frequency.
        if (info.wifi_band.empty()) {
            DWORD ch_size = 0;
            PULONG ch_ptr = nullptr;
            if (pQuery(client, &interface_guid, wlan_intf_opcode_channel_number, nullptr,
                       &ch_size, reinterpret_cast<PVOID*>(&ch_ptr), &value_type) == ERROR_SUCCESS &&
                ch_ptr != nullptr) {
                info.wifi_band = BandFromChannel(*ch_ptr);
                pFree(ch_ptr);
            }
        }

        // Distinguish Wi-Fi 6E when using 6 GHz band on 802.11ax.
        if (info.wifi_standard == L"Wi-Fi 6" && info.wifi_band == L"6 GHz") {
            info.wifi_standard = L"Wi-Fi 6E";
        }

        pFree(conn);
    }

    pClose(client, nullptr);
    FreeLibrary(wlan);
}

DWORD QueryBestRouteIfIndex() {
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    // Public DNS target used purely for local route table lookup (no packet sent).
    InetPtonW(AF_INET, L"223.5.5.5", &dst.sin_addr);
    DWORD if_index = 0;
    if (GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&dst), &if_index) == NO_ERROR && if_index != 0) {
        return if_index;
    }
    InetPtonW(AF_INET, L"8.8.8.8", &dst.sin_addr);
    if (GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&dst), &if_index) == NO_ERROR) {
        return if_index;
    }
    return 0;
}

struct AdapterAddressRecord {
    std::wstring friendly_name;
    std::wstring ipv4;
    std::wstring ipv6;
    std::wstring gateway;
    std::wstring dns_servers;
    bool has_gateway = false;
    bool has_routable_ip = false;
    ULONG ipv4_metric = 999999;
};

std::unordered_map<uint64_t, AdapterAddressRecord> QueryAdapterAddressMap() {
    std::unordered_map<uint64_t, AdapterAddressRecord> result;
    const ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;

    ULONG buf_len = 32 * 1024;
    std::vector<uint8_t> buffer(buf_len);
    ULONG ret = GetAdaptersAddresses(
        AF_UNSPEC, flags, nullptr,
        reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &buf_len);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(buf_len);
        ret = GetAdaptersAddresses(
            AF_UNSPEC, flags, nullptr,
            reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &buf_len);
    }
    if (ret != NO_ERROR) {
        return result;
    }

    for (auto* aa = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); aa != nullptr; aa = aa->Next) {
        AdapterAddressRecord rec;
        if (aa->FriendlyName) {
            rec.friendly_name = aa->FriendlyName;
        }
        rec.ipv4_metric = aa->Ipv4Metric;

        // Unicast IPv4 & IPv6
        std::wstring fallback_ipv4;
        std::wstring fallback_ipv6;
        for (auto* ua = aa->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
            const SOCKADDR* sa = ua->Address.lpSockaddr;
            if (!sa) {
                continue;
            }
            if (sa->sa_family == AF_INET) {
                const auto* sin = reinterpret_cast<const sockaddr_in*>(sa);
                const std::wstring s = SockAddrToString(sa);
                if (!IsApipaIpv4(sin)) {
                    if (rec.ipv4.empty()) {
                        rec.ipv4 = s;
                    }
                    rec.has_routable_ip = true;
                } else if (fallback_ipv4.empty()) {
                    fallback_ipv4 = s;
                }
            } else if (sa->sa_family == AF_INET6) {
                const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(sa);
                const std::wstring s = SockAddrToString(sa);
                if (!IsLinkLocalIpv6(sin6)) {
                    if (rec.ipv6.empty()) {
                        rec.ipv6 = s;
                    }
                    rec.has_routable_ip = true;
                } else if (fallback_ipv6.empty()) {
                    fallback_ipv6 = s;
                }
            }
        }
        if (rec.ipv4.empty()) {
            rec.ipv4 = fallback_ipv4;
        }
        if (rec.ipv6.empty()) {
            rec.ipv6 = fallback_ipv6;
        }

        // Default gateway (prefer IPv4, fallback IPv6)
        std::wstring gw_v6;
        for (auto* gw = aa->FirstGatewayAddress; gw != nullptr; gw = gw->Next) {
            const SOCKADDR* sa = gw->Address.lpSockaddr;
            if (!sa) {
                continue;
            }
            const std::wstring s = SockAddrToString(sa);
            if (s.empty()) {
                continue;
            }
            rec.has_gateway = true;
            if (sa->sa_family == AF_INET && rec.gateway.empty()) {
                rec.gateway = s;
            } else if (sa->sa_family == AF_INET6 && gw_v6.empty()) {
                gw_v6 = s;
            }
        }
        if (rec.gateway.empty()) {
            rec.gateway = gw_v6;
        }

        // DNS servers (up to 2 unique, filtering Windows dummy fec0:0:0:ffff::* entries)
        std::vector<std::wstring> dns_v4;
        std::vector<std::wstring> dns_v6;
        for (auto* dns = aa->FirstDnsServerAddress; dns != nullptr; dns = dns->Next) {
            const SOCKADDR* sa = dns->Address.lpSockaddr;
            if (!sa) {
                continue;
            }
            if (sa->sa_family == AF_INET6) {
                const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(sa);
                if (IsWindowsDummyDnsIpv6(sin6)) {
                    continue;
                }
                const std::wstring s = SockAddrToString(sa);
                if (!s.empty() && std::find(dns_v6.begin(), dns_v6.end(), s) == dns_v6.end()) {
                    dns_v6.push_back(s);
                }
            } else if (sa->sa_family == AF_INET) {
                const std::wstring s = SockAddrToString(sa);
                if (!s.empty() && std::find(dns_v4.begin(), dns_v4.end(), s) == dns_v4.end()) {
                    dns_v4.push_back(s);
                }
            }
        }

        std::vector<std::wstring> combined_dns;
        for (const auto& s : dns_v4) {
            if (combined_dns.size() < 2) {
                combined_dns.push_back(s);
            }
        }
        for (const auto& s : dns_v6) {
            if (combined_dns.size() < 2) {
                combined_dns.push_back(s);
            }
        }
        for (size_t i = 0; i < combined_dns.size(); ++i) {
            if (i > 0) {
                rec.dns_servers += L", ";
            }
            rec.dns_servers += combined_dns[i];
        }

        result.emplace(aa->Luid.Value, std::move(rec));
    }

    return result;
}

int KindPriority(AdapterKind kind) {
    switch (kind) {
    case AdapterKind::Ethernet:
        return 3;
    case AdapterKind::WiFi:
        return 2;
    case AdapterKind::Cellular:
        return 1;
    default:
        return 0;
    }
}

} // namespace

std::vector<PhysicalCounterSample> QueryPhysicalAdapterCounters() {
    std::vector<PhysicalCounterSample> samples;
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table) {
        return samples;
    }

    samples.reserve(table->NumEntries);
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (!IsPhysicalIfRow(row)) {
            continue;
        }
        samples.push_back(PhysicalCounterSample{
            row.InterfaceLuid.Value,
            row.InOctets,
            row.OutOctets,
        });
    }

    FreeMibTable(table);
    return samples;
}

ActiveAdapterInfo QueryActivePhysicalAdapter() {
    ActiveAdapterInfo info;

    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table) {
        return info;
    }

    const auto addr_map = QueryAdapterAddressMap();
    const DWORD best_if_index = QueryBestRouteIfIndex();

    const MIB_IF_ROW2* chosen = nullptr;

    // 1. Prefer OS best-route interface if it is an Up physical adapter.
    if (best_if_index != 0) {
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const MIB_IF_ROW2& row = table->Table[i];
            if (row.InterfaceIndex == best_if_index &&
                row.OperStatus == IfOperStatusUp &&
                IsPhysicalIfRow(row)) {
                chosen = &row;
                break;
            }
        }
    }

    // 2. Fallback when a VPN/TUN adapter holds the default route:
    //    pick the highest-priority Up physical adapter with a gateway / lowest metric.
    if (!chosen) {
        auto score_of = [&](const MIB_IF_ROW2& row) {
            const auto it = addr_map.find(row.InterfaceLuid.Value);
            const bool has_gw = (it != addr_map.end()) && it->second.has_gateway;
            const bool has_ip = (it != addr_map.end()) && it->second.has_routable_ip;
            const ULONG metric = (it != addr_map.end()) ? it->second.ipv4_metric : 999999UL;
            const int kind_prio = KindPriority(KindFromIfType(row.Type));
            return std::tuple<int, int, int, int>(
                has_gw ? 1 : 0,
                has_ip ? 1 : 0,
                -static_cast<int>(metric),
                kind_prio);
        };

        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const MIB_IF_ROW2& row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp || !IsPhysicalIfRow(row)) {
                continue;
            }
            if (!chosen || score_of(row) > score_of(*chosen)) {
                chosen = &row;
            }
        }
    }

    if (chosen) {
        info.connected = true;
        info.kind = KindFromIfType(chosen->Type);
        info.friendly_name = chosen->Alias;
        info.description = chosen->Description;
        info.rx_link_bps = chosen->ReceiveLinkSpeed;
        info.tx_link_bps = chosen->TransmitLinkSpeed;

        if (const auto it = addr_map.find(chosen->InterfaceLuid.Value); it != addr_map.end()) {
            if (!it->second.friendly_name.empty()) {
                info.friendly_name = it->second.friendly_name;
            }
            info.ipv4 = it->second.ipv4;
            info.ipv6 = it->second.ipv6;
            info.gateway = it->second.gateway;
            info.dns_servers = it->second.dns_servers;
        }

        if (info.kind == AdapterKind::WiFi) {
            PopulateWiFiDetails(chosen->InterfaceGuid, info);
        }
    }

    FreeMibTable(table);
    return info;
}

} // namespace netpeek
