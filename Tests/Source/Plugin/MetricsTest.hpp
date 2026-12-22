/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _METRICSTEST_HPP_
#define _METRICSTEST_HPP_

#include <JuceHeader.h>
#include <thread>

#include "Metrics.hpp"

namespace e47 {

class MetricsTest : UnitTest {
  public:
    MetricsTest() : UnitTest("Metrics") {}

    void runTest() override {
        beginTest("concurrent updates");
        TimeStatistic stat;
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; t++) {
            threads.emplace_back([&stat] {
                for (int i = 0; i < 1000; i++) {
                    stat.update(i % 2 == 0 ? 1.0 : 5.0);
                }
            });
        }
        for (auto& t : threads) {
            t.join();
        }
        stat.aggregate();
        auto hist = stat.get1minHistogram();
        expectEquals((int)hist.count, 4000);
        expectEquals(hist.min, 1.0);
        expectEquals(hist.max, 5.0);
        expectEquals(hist.avg, 3.0);

        beginTest("slow block summaries are limited to one per second");
        {
            std::atomic<uint32> last{0};
            std::atomic<int> suppressed{0};
            expectEquals(TimeTrace::TraceContext::allowSummary(last, suppressed, 5000), 0);
            expectEquals(TimeTrace::TraceContext::allowSummary(last, suppressed, 5001), -1);
            expectEquals(TimeTrace::TraceContext::allowSummary(last, suppressed, 5999), -1);
            expectEquals(TimeTrace::TraceContext::allowSummary(last, suppressed, 6000), 2);
            expectEquals(TimeTrace::TraceContext::allowSummary(last, suppressed, 7000), 0);
        }

        beginTest("overflow keeps the latest times");
        TimeStatistic small;
        for (int i = 0; i < 20000; i++) {
            small.update(i < 10000 ? 100.0 : 2.0);
        }
        small.aggregate();
        hist = small.get1minHistogram();
        expectEquals((int)hist.count, 8192);
        expectEquals(hist.max, 2.0);

        beginTest("without aggregation");
        TimeStatistic local(10, 2.0, false);
        local.update(32.0);
        local.aggregate();
        expectEquals((int)local.get1minHistogram().count, 0);
        expectEquals(local.getMostRecentAverage(), 1.0);

        beginTest("removed statistics");
        Metrics::getStatistic<TimeStatistic>("metrics_test");
        expectEquals((int)Metrics::getStats().count("metrics_test"), 1);
        Metrics::removeStatistic("metrics_test");
        expectEquals((int)Metrics::getStats().count("metrics_test"), 0);
    }
};

static MetricsTest metricsTest;

}  // namespace e47

#endif  // _METRICSTEST_HPP_
