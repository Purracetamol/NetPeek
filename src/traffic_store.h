#pragma once

#include "format_utils.h"
#include "net_info.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <unordered_map>
#include <vector>

namespace netpeek {

struct ByteTotals {
    uint64_t rx_bytes = 0;
    uint64_t tx_bytes = 0;

    uint64_t Total() const { return rx_bytes + tx_bytes; }
};

struct UsageSummary {
    ByteTotals today;
    ByteTotals week;
    ByteTotals month;
};

class TrafficStore {
public:
    explicit TrafficStore(std::filesystem::path ledger_path);

    bool Load();
    bool SaveAtomic();

    // Pure counter ingestion for unit testing and system sampling.
    void IngestCounters(LocalDate today, const std::vector<PhysicalCounterSample>& samples);

    // Samples current Windows physical adapter counters and updates today's bucket.
    void SampleSystemNow();

    UsageSummary GetSummary(LocalDate today) const;
    bool ResetAllData();

    bool IsDirty() const { return dirty_; }
    const std::filesystem::path& LedgerPath() const { return ledger_path_; }

private:
    struct CounterBaseline {
        uint64_t rx_octets = 0;
        uint64_t tx_octets = 0;
    };

    std::filesystem::path ledger_path_;
    std::map<LocalDate, ByteTotals> daily_totals_;
    std::unordered_map<uint64_t, CounterBaseline> baselines_;
    bool dirty_ = false;
};

} // namespace netpeek
