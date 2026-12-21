#ifndef _SPSCQUEUETEST_HPP_
#define _SPSCQUEUETEST_HPP_

#include <JuceHeader.h>

#include <memory>
#include <thread>

#include "SpscQueue.hpp"

namespace e47 {

class SpscQueueTest : public UnitTest {
  public:
    SpscQueueTest() : UnitTest("SpscQueue") {}

    void runTest() override {
        beginTest("Capacity");
        {
            SpscQueue<std::unique_ptr<int>> none(0), q(2);
            auto item = std::make_unique<int>(1);
            expect(!none.push(std::move(item)));
            expect(item != nullptr, "a refused item must stay with the caller");
            expect(!none.pop(item));
            expect(q.push(std::move(item)));
            expect(q.push(std::make_unique<int>(2)));
            expect(!q.push(std::make_unique<int>(3)));
            expectEquals((int)q.size(), 2);
            expect(q.pop(item) && *item == 1);
            expect(q.pop(item) && *item == 2);
            expect(!q.pop(item));
        }

        beginTest("Order between two threads");
        {
            constexpr int count = 200000;
            SpscQueue<int> q(8);
            std::thread writer([&q] {
                for (int i = 0; i < count; i++) {
                    while (!q.push(int(i))) {
                        std::this_thread::yield();
                    }
                }
            });
            int wrong = 0;
            for (int i = 0; i < count; i++) {
                int value = -1;
                while (!q.pop(value)) {
                    std::this_thread::yield();
                }
                wrong += value != i;
            }
            writer.join();
            expectEquals(wrong, 0);
        }
    }
};

static SpscQueueTest spscQueueTest;

}  // namespace e47

#endif  // _SPSCQUEUETEST_HPP_
