
#pragma once
#include "capture_queue.h"

struct MonitorStats {
    uint64_t processed;
    uint64_t bytes;
    uint64_t latencyNs;
    uint64_t maxLatencyNs;
};

static void consumeMetrics(
    MonitorStats& stats,const Dialogue& d) {

    uint64_t now=monotonicNs();

    uint64_t latency=
        d.queuedNs && now>=d.queuedNs
        ? now-d.queuedNs : 0;

    stats.processed++;
    stats.bytes+=d.len;
    stats.latencyNs+=latency;

    if(latency>stats.maxLatencyNs)
        stats.maxLatencyNs=latency;
}
