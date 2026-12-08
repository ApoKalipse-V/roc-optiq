// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <stddef.h>
#include <stdint.h>

// Borrowed, immutable arrays. Times are nanoseconds relative to the trace instance.
typedef struct
{
    int64_t timestamp;
    int64_t waves;
} rocprofvis_sqtt_sample_t;

typedef struct
{
    const char*                     label;
    const rocprofvis_sqtt_sample_t* samples;
    size_t                          count;
    int64_t                         peak;
} rocprofvis_sqtt_counter_t;

typedef struct
{
    int64_t     start;
    int64_t     end;
    int64_t     marker_id;
    const char* name;
    size_t      payload_offset;
    uint32_t    payload_size;  // Number of 32-bit words
    int64_t     payload_dropped;
    uint8_t     is_scope;
} rocprofvis_sqtt_event_t;

// Each nesting level has its own ordered, non-overlapping row.
typedef struct
{
    const char*                    slot;
    size_t                         depth;
    const rocprofvis_sqtt_event_t* events;
    size_t                         count;
} rocprofvis_sqtt_lane_t;

typedef struct
{
    const rocprofvis_sqtt_counter_t* counters;
    size_t                           counter_count;
    const rocprofvis_sqtt_lane_t*    lanes;
    size_t                           lane_count;
    size_t                           slot_count;
    const uint32_t*                  payload;
    int64_t                          min_time;
    int64_t                          max_time;
} rocprofvis_sqtt_data_t;
