#pragma once

// Periodically logs Process9 heap usage and raw-source counters to
// /luma/logs/p9heap.log while the lazy raw-source backend is active.
void RawHeapMonitor_Start(void);
