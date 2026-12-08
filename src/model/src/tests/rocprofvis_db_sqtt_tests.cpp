// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <string_view>
#include "rocprofvis_db_sqtt.h"
#include "sqlite3.h"

TEST_CASE("SQTT marker scopes follow wave instances and capture segments", "[sqtt]")
{
    sqlite3* raw = nullptr;
    REQUIRE(sqlite3_open(":memory:", &raw) == SQLITE_OK);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    RocProfVis::DataModel::SqttTracks                  tracks;
    REQUIRE(tracks.Read(raw, "a", 100, "", nullptr));
    CHECK(tracks.Data().lane_count == 0);

    // The slot is reused across waves, segments and capture GUIDs. Row IDs give
    // the decoder order even when calibrated timestamps coincide or run backwards.
    const char* sql = R"sql(
        CREATE TABLE rocpd_info_agent(guid, id, type_index);
        INSERT INTO rocpd_info_agent VALUES ('a', 7, 1), ('b', 7, 1);
        CREATE TABLE rocpd_sqtt_marker(guid,id,agent_id DEFAULT 7,se DEFAULT 0,
            cu DEFAULT 2,simd DEFAULT 0,wave DEFAULT 3,segment,timestamp,flags,
            name,marker_id,payload,payload_dropped DEFAULT 0);
        INSERT INTO rocpd_sqtt_marker(guid,id,segment,timestamp,flags,name,marker_id,payload,payload_dropped)
        VALUES ('a', 1,0,100,6,'outer',1,NULL,0),
               ('a', 2,0,105,2,'inner',2,NULL,0),
               ('a', 3,0,104,0,NULL,9,X'7856341204030201',2),
               ('a', 4,0,110,3,'replacement',3,NULL,0),
               ('a', 5,0,120,8,'ignored',4,NULL,0),
               ('a', 6,0,125,2,'old wave',5,NULL,0),
               ('a', 7,0,130,6,'new wave',6,NULL,0),
               ('a', 8,1,137,2,'next segment',7,NULL,0),
               ('a', 9,1,140,0,'last',8,NULL,0),
               ('a',10,1,NULL,0,'uncalibrated',8,NULL,0),
               ('b', 1,0,150,2,'other process',1,NULL,0);
        CREATE TABLE rocpd_sqtt_counter(guid,id,agent_id,name,timestamp,waves);
        INSERT INTO rocpd_sqtt_counter VALUES ('a',2,7,'outer',120,0), ('a',1,7,'outer',100,4);
    )sql";
    REQUIRE(sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
    REQUIRE(tracks.Read(raw, "a", 100, "Source 0 ", nullptr));
    REQUIRE(tracks.Read(raw, "b", INT64_MAX, "Source 1 ", nullptr));
    const auto data = tracks.Data();
    REQUIRE(data.slot_count == 2);
    REQUIRE(data.lane_count == 4);
    REQUIRE(data.counter_count == 1);
    CHECK(data.counters[0].peak == 4);
    REQUIRE(data.counters[0].count == 2);
    CHECK(data.counters[0].samples[0].timestamp == 0);
    CHECK(data.counters[0].samples[1].timestamp == 20);
    CHECK(std::string_view(data.lanes[0].slot) == "Source 0 GPU 1 SE 0 CU 2 SIMD 0 wave 3");
    REQUIRE(data.lanes[0].count == 5);
    const auto* top = data.lanes[0].events;
    CHECK(top[0].end == 20);
    CHECK(std::string_view(top[1].name) == "invalid marker data");
    CHECK(top[2].end == 25);
    CHECK(top[3].end == 30);
    CHECK(top[4].end == 40);
    REQUIRE(data.lanes[1].count == 3);
    CHECK(data.lanes[1].events[0].end == 10);
    CHECK(data.lanes[1].events[1].start == 10);
    CHECK(data.lanes[1].events[1].end == 20);
    REQUIRE(data.lanes[2].count == 1);
    const auto& point = data.lanes[2].events[0];
    CHECK_FALSE(point.is_scope);
    CHECK(point.start == 5);
    CHECK(std::string_view(point.name) == "marker#9");
    REQUIRE(point.payload_size == 2);
    CHECK(data.payload[point.payload_offset] == 0x12345678);
    CHECK(data.payload[point.payload_offset + 1] == 0x01020304);
    CHECK(point.payload_dropped == 2);
    REQUIRE(data.lanes[3].count == 1);
    CHECK(data.lanes[3].events[0].start == 0);
    CHECK(data.min_time == 0);
    CHECK(data.max_time == 40);
}
