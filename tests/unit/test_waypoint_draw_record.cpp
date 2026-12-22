#include "doctest.h"
#include <memory>
#include <vector>

namespace {
// The production extraction loop runs against a CPU-only appearance double.
// A new extract epoch invalidates the previous record even without a tick edit.
struct Marker {
    int epoch = 1, recordedEpoch = 0, live = 7, recorded = 0;
    void captureDrawRecord() { recorded = live; recordedEpoch = epoch; }
    bool drawRecordCurrent() const { return recordedEpoch == epoch; }
};
struct Order { int point; };
struct Row {
    std::vector<int> waypoints, overviewPath;
    std::vector<std::shared_ptr<Marker>> waypointMarkers;
};
void extract(Row& row, const std::vector<Order>& tacOrderQueue,
             const std::vector<std::shared_ptr<Marker>>& queueMarkers) {
    const int numTacOrdersQueued = static_cast<int>(tacOrderQueue.size());
// Includes the production loop and the closing brace of extractHudPaths.
#include "waypoint_draw_record.inc"
}

TEST_CASE("waypoint_draw_record/queued_markers_are_current_at_extract") {
    auto first = std::make_shared<Marker>();
    auto last = std::make_shared<Marker>();
    const std::vector<Order> orders{{10}, {20}, {30}};
    const std::vector<std::shared_ptr<Marker>> markers{first, nullptr, last};
    for (int epoch = 1; epoch <= 2; ++epoch) {
        first->epoch = last->epoch = epoch;
        first->live = 7 * epoch;
        Row row;
        extract(row, orders, markers);
        REQUIRE(row.waypointMarkers.size() == 3);
        CHECK(row.waypointMarkers == markers);
        CHECK(row.waypoints == std::vector<int>{10, 20, 30});
        CHECK(row.overviewPath == row.waypoints);
        CHECK(first->drawRecordCurrent());
        CHECK(last->drawRecordCurrent());
        CHECK(first->recorded == 7 * epoch);
        first->live = 99; // the following tick cannot change the extracted copy
        CHECK(first->recorded == 7 * epoch);
    }
}
