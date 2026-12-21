#ifndef _SPSCQUEUE_HPP_
#define _SPSCQUEUE_HPP_

#include <JuceHeader.h>

#include <vector>

namespace e47 {

// Lock-free queue for exactly one pushing and one popping thread.
template <typename T>
class SpscQueue {
  public:
    // AbstractFifo always keeps one slot free
    explicit SpscQueue(size_t capacity) : m_fifo((int)capacity + 1), m_slots(capacity + 1) {}

    size_t size() const { return (size_t)m_fifo.getNumReady(); }

    // When the queue is full, this returns false and leaves the item untouched
    bool push(T&& item) {
        auto scope = m_fifo.write(1);
        if (scope.blockSize1 == 0) {
            return false;
        }
        m_slots[(size_t)scope.startIndex1] = std::move(item);
        return true;
    }

    bool pop(T& item) {
        auto scope = m_fifo.read(1);
        if (scope.blockSize1 == 0) {
            return false;
        }
        item = std::move(m_slots[(size_t)scope.startIndex1]);
        return true;
    }

  private:
    AbstractFifo m_fifo;
    std::vector<T> m_slots;
};

}  // namespace e47

#endif  // _SPSCQUEUE_HPP_
