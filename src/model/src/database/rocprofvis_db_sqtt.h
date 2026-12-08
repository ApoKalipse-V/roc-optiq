// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <string>
#include <unordered_set>
#include <vector>
#include "rocprofvis_sqtt.h"

struct sqlite3;

namespace RocProfVis
{
namespace DataModel
{
class Future;

class SqttTracks
{
public:
    bool                   Read(sqlite3*           db,
                                const std::string& guid,
                                int64_t            origin,
                                const std::string& source,
                                Future*            future);
    rocprofvis_sqtt_data_t Data() const;

private:
    std::vector<std::vector<rocprofvis_sqtt_sample_t>> m_samples;
    std::vector<std::vector<rocprofvis_sqtt_event_t>>  m_events;
    std::vector<rocprofvis_sqtt_counter_t>             m_counters;
    std::vector<rocprofvis_sqtt_lane_t>                m_lanes;
    std::vector<uint32_t>                              m_payload;
    std::unordered_set<std::string>                    m_names;
    size_t                                             m_slots    = 0;
    int64_t                                            m_min_time = INT64_MAX;
    int64_t                                            m_max_time = INT64_MIN;
};
}  // namespace DataModel
}  // namespace RocProfVis
