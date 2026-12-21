/*
 * Copyright (c) 2026 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _PROCESSORTEST_HPP_
#define _PROCESSORTEST_HPP_

#include <JuceHeader.h>

#include "ProcessorChain.hpp"
#include "Processor.hpp"

namespace e47 {

// no plugins needed, so this runs everywhere
class ProcessorParamTest : UnitTest {
  public:
    ProcessorParamTest() : UnitTest("ProcessorParam") {}

    void runTest() override {
        runParamChanges();
        runChainIndex();
        runBypassDelay();
    }

  private:
    LogTag m_tag{"test"};

    std::unique_ptr<ProcessorChain> createChain() {
        return std::make_unique<ProcessorChain>(&m_tag, ProcessorChain::createBussesProperties(2, 2, 0),
                                                HandshakeRequest());
    }

    void runParamChanges() {
        beginTest("Parameter changes from non-message threads are sent by the flush");

        auto chain = createChain();
        auto proc = std::make_shared<Processor>(*chain, "VST3-0", 48000.0, 512);
        proc->m_listners.push_back(std::make_unique<Processor::Listener>(proc.get(), 0, 2));
        auto& listener = *proc->m_listners.back();

        StringArray calls;
        proc->onParamValueChange = [&](int, int, int paramIdx, float val) {
            calls.add("v" + String(paramIdx) + "=" + String(val, 1));
        };
        proc->onParamGestureChange = [&](int, int, int paramIdx, float starting) {
            calls.add((starting > 0 ? "start" : "end") + String(paramIdx));
        };

        listener.parameterGestureChanged(1, true);
        listener.parameterValueChanged(1, 0.2f);
        listener.parameterValueChanged(1, 0.5f);
        listener.parameterGestureChanged(1, false);
        listener.parameterValueChanged(2, 0.5f);  // out of range
        expect(calls.isEmpty());

        proc->flushParamChanges();
        expectEquals(calls.joinIntoString(","), String("start1,v1=0.5,end1"));

        calls.clear();
        proc->flushParamChanges();
        expect(calls.isEmpty());
    }

    void runChainIndex() {
        beginTest("Chain indexes are renumbered after deleting a processor");

        auto chain = createChain();
        std::vector<std::shared_ptr<Processor>> procs;
        for (int i = 0; i < 3; i++) {
            procs.push_back(std::make_shared<Processor>(*chain, "VST3-0", 48000.0, 512));
            chain->addProcessor(procs.back());
        }

        chain->delProcessor(0);

        expectEquals(procs[1]->m_chainIdx, 0);
        expectEquals(procs[2]->m_chainIdx, 1);
    }

    void runBypassDelay() {
        beginTest("Bypass delay line continues with the audio fed while processing");

        AudioRingBuffer<float> ring(1, 8);
        ring.clear();
        ring.setReadOffset(4);

        float processed[] = {1, 2, 3, 4, 5, 6};
        Processor::feedDelay(ring, processed, 6);

        float bypassed[] = {7, 8, 9, 10, 11, 12};
        Processor::delayChannel(ring, bypassed, 6);

        for (int i = 0; i < 6; i++) {
            expectEquals(bypassed[i], (float)(i + 3));
        }
    }
};

static ProcessorParamTest processorParamTest;

}  // namespace e47

#endif  // _PROCESSORTEST_HPP_
