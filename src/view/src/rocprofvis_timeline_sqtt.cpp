// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include "rocprofvis_timeline_view.h"

namespace RocProfVis
{
namespace View
{
static void
DrawCounter(const rocprofvis_sqtt_counter_t& counter,
            TimePixelTransform&              time,
            ImVec2                           min,
            ImVec2                           max,
            ImU32                            color)
{
    const auto* end   = counter.samples + counter.count;
    auto        after = [&](double ns) {
        return std::upper_bound(
            counter.samples, end, ns, [](double t, const rocprofvis_sqtt_sample_t& s) {
                return t < s.timestamp;
            });
    };
    auto sample = after(time.GetVMinX());
    if(sample != counter.samples)
    {
        --sample;  // Carry the previous step into the viewport.
    }
    const float scale = (max.y - min.y - 4) / std::max<int64_t>(1, counter.peak);
    auto        y     = [&](int64_t value) { return max.y - 2 - value * scale; };
    ImDrawList* draw  = ImGui::GetWindowDrawList();
    // Keep the extrema when several transitions land on the same pixel.
    while(sample != end && sample->timestamp <= time.GetVMaxX())
    {
        float         x     = std::max(0.0f, std::floor(time.RawTimeToPixel(sample->timestamp)));
        const int64_t first = sample->waves;
        int64_t       low = first, high = first, last = first;
        do
        {
            last = sample->waves;
            low  = std::min(low, last);
            high = std::max(high, last);
            ++sample;
        } while(sample != end && time.RawTimeToPixel(sample->timestamp) < x + 1);
        float next =
            sample == end ? max.x : std::min(max.x, min.x + time.RawTimeToPixel(sample->timestamp));
        if(sample != end && next < max.x)
        {
            draw->AddLine({next, y(last)}, {next, y(sample->waves)}, color);
        }
        draw->AddLine({min.x + x, y(high)}, {min.x + x, y(low)}, color);
        draw->AddLine({min.x + x, y(last)}, {next, y(last)}, color);
    }

    if(ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max))
    {
        double ns = time.GetMinX() + time.PixelToTime(ImGui::GetMousePos().x - min.x);
        auto   it = after(ns);
        if(it != counter.samples)
        {
            ImGui::SetTooltip("%s\n%" PRId64 " waves", counter.label, (it - 1)->waves);
        }
    }
}

static void
DrawWaveLane(const rocprofvis_sqtt_lane_t& lane,
             const uint32_t*               payload,
             TimePixelTransform&           time,
             ImVec2                        min,
             ImVec2                        max,
             SettingsManager&              settings)
{
    const auto* end   = lane.events + lane.count;
    auto        event = std::lower_bound(
        lane.events, end, time.GetVMinX(), [](const rocprofvis_sqtt_event_t& e, double t) {
            return e.end < t;
        });
    ImDrawList*                    draw    = ImGui::GetWindowDrawList();
    const auto&                    colors  = settings.GetColorWheel();
    const rocprofvis_sqtt_event_t* hovered = nullptr;
    const bool hover = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(min, max);
    for(; event != end && event->start <= time.GetVMaxX(); ++event)
    {
        float left  = std::max(min.x, min.x + time.RawTimeToPixel(event->start));
        float right = std::min(max.x, min.x + time.RawTimeToPixel(event->end));
        ImU32 color = colors[static_cast<uint64_t>(event->marker_id) % colors.size()];
        if(event->is_scope)
        {
            right = std::max(right, left + 1);
            draw->AddRectFilled({left, min.y + 1}, {right, max.y - 1}, color);
            if(right - left > ImGui::GetFontSize() &&
               right - left > ImGui::CalcTextSize(event->name).x + 4)
            {
                draw->AddText(
                    {left + 2, min.y + 1}, settings.GetColor(Colors::kTextMain), event->name);
            }
        }
        else
        {
            float           mid = (min.y + max.y) * 0.5f;
            constexpr float r   = 4;
            draw->AddQuadFilled(
                {left, mid - r}, {left + r, mid}, {left, mid + r}, {left - r, mid}, color);
            right = left + r;
            left -= r;
        }
        if(hover && ImGui::GetMousePos().x >= left && ImGui::GetMousePos().x <= right)
        {
            hovered = event;
        }
    }
    if(hovered && ImGui::BeginTooltip())
    {
        ImGui::TextUnformatted(lane.slot);
        ImGui::Text("%s (marker %" PRId64 ")", hovered->name, hovered->marker_id);
        ImGui::Text("Start %" PRId64 " ns", hovered->start);
        if(hovered->is_scope)
        {
            ImGui::Text("Duration %" PRId64 " ns", hovered->end - hovered->start);
        }
        if(hovered->payload_size)
        {
            ImGui::TextUnformatted("Payload");
            for(uint32_t i = 0; i < hovered->payload_size; ++i)
            {
                if(i % 4)
                {
                    ImGui::SameLine();
                }
                ImGui::Text("0x%08" PRIx32, payload[hovered->payload_offset + i]);
            }
        }
        if(hovered->payload_dropped)
        {
            ImGui::Text("Dropped words %" PRId64, hovered->payload_dropped);
        }
        ImGui::EndTooltip();
    }
}

void
TimelineView::RenderSqttTracks()
{
    const auto& tracks = m_data_provider.GetSqttTracks();
    m_sqtt_height      = 0;
    if(!tracks.counter_count && !tracks.lane_count)
    {
        return;
    }

    const float top        = ImGui::GetCursorPosY();
    const float row        = ImGui::GetFrameHeight();
    auto        render_row = [&](const char* label, float height, auto plot) {
        ImVec2      pos = ImGui::GetCursorScreenPos();
        ImVec2      min(pos.x + m_sidebar_size, pos.y);
        ImVec2      max(min.x + m_tpt->GetGraphSizeX(), pos.y + height);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, max, m_settings.GetColor(Colors::kBgPanel));
        RenderTimeRangeSelectionFill(draw, pos, max);
        if(label)
        {
            draw->PushClipRect(pos, {min.x, max.y}, true);
            draw->AddText({pos.x + ImGui::GetStyle().FramePadding.x, pos.y + 1},
                          m_settings.GetColor(Colors::kTextMain),
                          label);
            draw->PopClipRect();
        }
        draw->PushClipRect(min, max, true);
        plot(min, max);
        draw->PopClipRect();
        draw->AddLine(
            {pos.x, max.y - 1}, {max.x, max.y - 1}, m_settings.GetColor(Colors::kTableBorderLight));
        ImGui::Dummy({0, height});
    };

    ImGuiListClipper counters;
    counters.Begin(static_cast<int>(tracks.counter_count), 2 * row);
    while(counters.Step())
    {
        for(int i = counters.DisplayStart; i < counters.DisplayEnd; ++i)
        {
            const auto& c = tracks.counters[i];
            render_row(c.label, 2 * row, [&](ImVec2 min, ImVec2 max) {
                DrawCounter(c, *m_tpt, min, max, m_settings.GetColor(Colors::kLineChartColor));
            });
        }
    }

    bool show_slots = false;
    if(tracks.slot_count)
    {
        show_slots =
            ImGui::TreeNodeEx("sqtt_slots",
                              ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding,
                              "SQTT wave slots (%zu)",
                              tracks.slot_count);
        if(show_slots && ImGui::IsItemToggledOpen())
        {
            ImGui::SetScrollHereY(0.0f);
        }
        ImGui::SameLine(0, 8);
    }
    if(ImGui::SmallButton("Zoom to SQTT"))
    {
        double start = static_cast<double>(tracks.min_time);
        ZoomToTimeSpan(start, std::max(start + 1.0, static_cast<double>(tracks.max_time)));
    }

    if(show_slots)
    {
        ImGuiListClipper lanes;
        lanes.Begin(static_cast<int>(tracks.lane_count), row);
        while(lanes.Step())
        {
            for(int i = lanes.DisplayStart; i < lanes.DisplayEnd; ++i)
            {
                const auto& lane = tracks.lanes[i];
                render_row(lane.depth == 0 ? lane.slot : nullptr, row, [&](ImVec2 min, ImVec2 max) {
                    DrawWaveLane(lane, tracks.payload, *m_tpt, min, max, m_settings);
                });
            }
        }
    }
    m_sqtt_height = ImGui::GetCursorPosY() - top;
}
}  // namespace View
}  // namespace RocProfVis
