// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_db_future.h"
#include "rocprofvis_db_sqtt.h"
#include "spdlog/spdlog.h"
#include "sqlite3.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string_view>
#include <unordered_map>

namespace RocProfVis
{
namespace DataModel
{
template <typename Callback>
static bool
ReadRows(sqlite3* db, const char* sql, const std::string& guid, Future* future, Callback row)
{
    sqlite3_stmt* raw = nullptr;
    int           rc  = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
    if(rc == SQLITE_OK && sqlite3_bind_parameter_count(raw))
    {
        rc = sqlite3_bind_text(raw, 1, guid.c_str(), -1, SQLITE_STATIC);
    }
    if(rc == SQLITE_OK)
    {
        while((rc = sqlite3_step(raw)) == SQLITE_ROW)
        {
            if(future && future->Interrupted())
            {
                return false;
            }
            row(raw);
        }
    }
    if(rc != SQLITE_DONE)
    {
        spdlog::error("Reading SQTT tracks: {}", sqlite3_errmsg(db));
    }
    return rc == SQLITE_DONE;
}

static const char*
ColumnText(sqlite3_stmt* row, int column)
{
    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(row, column));
    return text ? text : "";
}

bool
SqttTracks::Read(sqlite3*           db,
                 const std::string& guid,
                 int64_t            origin,
                 const std::string& source,
                 Future*            future)
{
    bool counters = false;
    bool markers  = false;
    if(!ReadRows(db,
                 "SELECT name FROM sqlite_master WHERE name IN "
                 "('rocpd_sqtt_marker','rocpd_sqtt_counter')",
                 guid,
                 future,
                 [&](sqlite3_stmt* row) {
                     std::string_view name = ColumnText(row, 0);
                     counters |= name == "rocpd_sqtt_counter";
                     markers |= name == "rocpd_sqtt_marker";
                 }))
    {
        return false;
    }
    if(!markers && !counters)
    {
        return true;
    }

    std::unordered_map<int64_t, std::string> agents;
    if(!ReadRows(db,
                 "SELECT id,type_index FROM rocpd_info_agent WHERE guid=?",
                 guid,
                 future,
                 [&](sqlite3_stmt* row) {
                     agents.emplace(sqlite3_column_int64(row, 0),
                                    source + "GPU " + ColumnText(row, 1));
                 }))
    {
        return false;
    }
    auto gpu = [&](int64_t id) {
        auto it = agents.find(id);
        return it == agents.end() ? source + "GPU agent " + std::to_string(id) : it->second;
    };
    int64_t first_time = INT64_MAX;
    int64_t last_time  = INT64_MIN;
    auto    time       = [&](int64_t ns) {
        first_time = std::min(first_time, ns);
        last_time  = std::max(last_time, ns);
        return ns;
    };

    const size_t first_counter       = m_counters.size();
    const size_t first_instance_lane = m_lanes.size();
    int64_t      agent               = -1;
    std::string  scope;
    auto         add_sample = [&](sqlite3_stmt* row) {
        int64_t     id   = sqlite3_column_int64(row, 0);
        const char* name = ColumnText(row, 1);
        if(id != agent || scope != name || m_counters.size() == first_counter)
        {
            agent             = id;
            scope             = name;
            const char* label = m_names.emplace(gpu(id) + " waves in " + name).first->c_str();
            m_counters.push_back({label, nullptr, 0, 0});
            m_samples.emplace_back();
        }
        int64_t waves = sqlite3_column_int64(row, 3);
        m_samples.back().push_back({time(sqlite3_column_int64(row, 2)), waves});
        auto& counter = m_counters.back();
        counter.peak  = std::max(counter.peak, waves);
    };
    if(counters &&
       !ReadRows(db,
                 "SELECT agent_id,name,timestamp,waves FROM rocpd_sqtt_counter "
                 "WHERE guid=? AND timestamp IS NOT NULL ORDER BY agent_id,name,timestamp,id",
                 guid,
                 future,
                 add_sample))
    {
        return false;
    }

    // Decoder flags persisted by rocprofv3. The stack belongs to a wave instance,
    // while its display lanes belong to the reusable hardware slot.
    constexpr int          EXIT_PREVIOUS = 1, ENTER = 2, NEW_WAVE = 4, INVALID = 8;
    std::array<int64_t, 5> previous{};
    size_t                 first_lane = m_lanes.size();
    size_t                 depth      = 0;
    const char*            slot       = nullptr;
    int64_t                segment    = 0;
    int64_t                last       = 0;
    auto                   close      = [&](size_t target) {
        while(depth > target)
        {
            --depth;
            m_events[first_lane + depth].back().end = last;
        }
    };

    auto add_marker = [&](sqlite3_stmt* row) {
        std::array<int64_t, 5> key;
        for(int i = 0; i < 5; ++i)
        {
            key[i] = sqlite3_column_int64(row, i);
        }
        int64_t next_segment = sqlite3_column_int64(row, 5);
        int64_t ns           = time(sqlite3_column_int64(row, 6));
        int     flags        = sqlite3_column_int(row, 7);
        if(!slot || key != previous || segment != next_segment || (flags & NEW_WAVE))
        {
            close(0);
        }
        if(!slot || key != previous)
        {
            first_lane = m_lanes.size();
            slot       = m_names
                       .emplace(fmt::format("{} SE {} CU {} SIMD {} wave {}",
                                            gpu(key[0]),
                                            key[1],
                                            key[2],
                                            key[3],
                                            key[4]))
                       .first->c_str();
            previous = key;
            last     = ns;
        }
        segment = next_segment;
        last    = std::max(last, ns);
        if(flags & INVALID)
        {
            close(0);
        }
        if(flags & EXIT_PREVIOUS)
        {
            if(depth)
            {
                close(depth - 1);
            }
            if(!(flags & ENTER))
            {
                return;
            }
        }

        if(first_lane + depth == m_lanes.size())
        {
            m_lanes.push_back({slot, depth, nullptr, 0});
            m_events.emplace_back();
            m_slots += depth == 0;
        }
        int64_t     id       = sqlite3_column_int64(row, 9);
        const char* name     = (flags & INVALID) ? "invalid marker data" : ColumnText(row, 8);
        const char* label    = *name ? m_names.insert(name).first->c_str()
                                     : m_names.emplace("marker#" + std::to_string(id)).first->c_str();
        uint32_t    words    = static_cast<uint32_t>(sqlite3_column_bytes(row, 10)) / 4;
        auto*       bytes    = static_cast<const uint8_t*>(sqlite3_column_blob(row, 10));
        bool        is_scope = flags & ENTER;
        m_events[first_lane + depth].push_back({last,
                                                last,
                                                id,
                                                label,
                                                m_payload.size(),
                                                words,
                                                sqlite3_column_int64(row, 11),
                                                is_scope});
        for(uint32_t i = 0; i < words; ++i, bytes += 4)
        {
            m_payload.push_back(uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
                                (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24));
        }
        depth += is_scope;
    };
    if(markers &&
       !ReadRows(db,
                 "SELECT agent_id,se,cu,simd,wave,segment,timestamp,flags,name,marker_id,payload,"
                 "payload_dropped FROM rocpd_sqtt_marker WHERE guid=? AND timestamp IS NOT NULL "
                 "ORDER BY agent_id,se,cu,simd,wave,segment,id",
                 guid,
                 future,
                 add_marker))
    {
        return false;
    }
    close(0);
    if(first_time == INT64_MAX)
    {
        return true;
    }
    // A marker-only capture has no API or dispatch to supply the time origin.
    if(origin == INT64_MAX)
    {
        origin = first_time;
    }
    m_min_time = std::min(m_min_time, first_time - origin);
    m_max_time = std::max(m_max_time, last_time - origin);

    // Publish spans only once their backing arrays have stopped growing.
    for(size_t i = first_counter; i < m_counters.size(); ++i)
    {
        for(auto& sample : m_samples[i])
        {
            sample.timestamp -= origin;
        }
        m_counters[i].samples = m_samples[i].data();
        m_counters[i].count   = m_samples[i].size();
    }
    for(size_t i = first_instance_lane; i < m_lanes.size(); ++i)
    {
        for(auto& event : m_events[i])
        {
            event.start -= origin;
            event.end -= origin;
        }
        m_lanes[i].events = m_events[i].data();
        m_lanes[i].count  = m_events[i].size();
    }
    return true;
}

rocprofvis_sqtt_data_t
SqttTracks::Data() const
{
    return {m_counters.data(),
            m_counters.size(),
            m_lanes.data(),
            m_lanes.size(),
            m_slots,
            m_payload.data(),
            m_min_time,
            m_max_time};
}
}  // namespace DataModel
}  // namespace RocProfVis
