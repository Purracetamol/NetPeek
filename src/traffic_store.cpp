#include "traffic_store.h"

#include <windows.h>

#include <charconv>
#include <fstream>
#include <sstream>
#include <string>

namespace netpeek {

namespace {

bool ParseUint64(std::string_view text, uint64_t& out) {
    if (text.empty()) {
        return false;
    }
    uint64_t val = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
    if (ec != std::errc{} || ptr != text.data() + text.size()) {
        return false;
    }
    out = val;
    return true;
}

} // namespace

TrafficStore::TrafficStore(std::filesystem::path ledger_path)
    : ledger_path_(std::move(ledger_path)) {}

bool TrafficStore::Load() {
    daily_totals_.clear();
    dirty_ = false;

    std::ifstream ifs(ledger_path_, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }

    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }

        const size_t t1 = line.find('\t');
        if (t1 == std::string::npos) {
            continue;
        }
        const size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) {
            continue;
        }

        const std::string_view date_sv(line.data(), t1);
        const std::string_view rx_sv(line.data() + t1 + 1, t2 - (t1 + 1));
        const std::string_view tx_sv(line.data() + t2 + 1, line.size() - (t2 + 1));

        const auto parsed_date = ParseDateIso(date_sv);
        uint64_t rx = 0;
        uint64_t tx = 0;
        if (!parsed_date || !ParseUint64(rx_sv, rx) || !ParseUint64(tx_sv, tx)) {
            continue;
        }

        daily_totals_[*parsed_date] = ByteTotals{rx, tx};
    }

    return true;
}

bool TrafficStore::SaveAtomic() {
    std::ostringstream oss;
    oss << "# NetPeek Daily Usage Ledger (date\\trx_bytes\\ttx_bytes)\n";
    for (const auto& [date, totals] : daily_totals_) {
        oss << FormatDateIso(date) << '\t'
            << totals.rx_bytes << '\t'
            << totals.tx_bytes << '\n';
    }
    const std::string content = oss.str();

    std::filesystem::path tmp_path = ledger_path_;
    tmp_path += L".tmp";

    HANDLE hfile = CreateFileW(
        tmp_path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hfile == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD written = 0;
    const BOOL write_ok = WriteFile(
        hfile,
        content.data(),
        static_cast<DWORD>(content.size()),
        &written,
        nullptr);
    const BOOL flush_ok = write_ok ? FlushFileBuffers(hfile) : FALSE;
    CloseHandle(hfile);

    if (!write_ok || written != content.size() || !flush_ok) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }

    if (!MoveFileExW(
            tmp_path.c_str(),
            ledger_path_.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }

    dirty_ = false;
    return true;
}

void TrafficStore::IngestCounters(LocalDate today, const std::vector<PhysicalCounterSample>& samples) {
    for (const auto& sample : samples) {
        const auto it = baselines_.find(sample.luid);
        if (it == baselines_.end()) {
            // Establish baseline without counting pre-startup boot traffic.
            baselines_.emplace(sample.luid, CounterBaseline{sample.rx_octets, sample.tx_octets});
            continue;
        }

        auto& prev = it->second;
        const uint64_t delta_rx = (sample.rx_octets >= prev.rx_octets)
            ? (sample.rx_octets - prev.rx_octets)
            : sample.rx_octets;
        const uint64_t delta_tx = (sample.tx_octets >= prev.tx_octets)
            ? (sample.tx_octets - prev.tx_octets)
            : sample.tx_octets;

        prev.rx_octets = sample.rx_octets;
        prev.tx_octets = sample.tx_octets;

        if (delta_rx > 0 || delta_tx > 0) {
            auto& bucket = daily_totals_[today];
            bucket.rx_bytes += delta_rx;
            bucket.tx_bytes += delta_tx;
            dirty_ = true;
        }
    }
}

void TrafficStore::SampleSystemNow() {
    IngestCounters(GetTodayLocalDate(), QueryPhysicalAdapterCounters());
}

UsageSummary TrafficStore::GetSummary(LocalDate today) const {
    UsageSummary summary{};
    for (const auto& [date, totals] : daily_totals_) {
        if (date == today) {
            summary.today.rx_bytes += totals.rx_bytes;
            summary.today.tx_bytes += totals.tx_bytes;
        }
        if (IsSameIsoWeek(date, today)) {
            summary.week.rx_bytes += totals.rx_bytes;
            summary.week.tx_bytes += totals.tx_bytes;
        }
        if (IsSameMonth(date, today)) {
            summary.month.rx_bytes += totals.rx_bytes;
            summary.month.tx_bytes += totals.tx_bytes;
        }
    }
    return summary;
}

bool TrafficStore::ResetAllData() {
    daily_totals_.clear();
    dirty_ = true;
    return SaveAtomic();
}

} // namespace netpeek
