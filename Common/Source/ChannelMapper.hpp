/*
 * Copyright (c) 2021 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 */

#ifndef _CHANNELMAPPER_HPP_
#define _CHANNELMAPPER_HPP_

#include <JuceHeader.h>
#include <set>
#include <bitset>

#include "Utils.hpp"
#include "ChannelSet.hpp"

namespace e47 {

class ChannelMapper : public LogTagDelegate {
  public:
    ChannelMapper(LogTag* tag) : LogTagDelegate(tag) { reset(); }
    ChannelMapper(LogTag* tag, const ChannelSet& activeChannels, bool pluginMode) : ChannelMapper(tag) {
        createMappingInternal(activeChannels, pluginMode);
    }

    void createPluginMapping(const ChannelSet& activeChannels) {
        traceScope();
        createMappingInternal(activeChannels, true);
    }

    void createServerMapping(const ChannelSet& activeChannels) {
        traceScope();
        createMappingInternal(activeChannels, false);
    }

    void reset() {
        traceScope();
        m_fwdMap.fill(-1);
        m_revMap.fill(-1);
    }

    template <typename T>
    void map(const AudioBuffer<T>* src, AudioBuffer<T>* dst) const {
        traceScope();
        mapInternal(src, dst, false);
    }

    template <typename T>
    void mapReverse(const AudioBuffer<T>* src, AudioBuffer<T>* dst) const {
        traceScope();
        mapInternal(src, dst, true);
    }

    void print() const {
        traceScope();
        logln("channel mapping:");
        for (int ch = 0; ch < Defaults::PLUGIN_CHANNELS_MAX; ch++) {
            int chMapped = getMappedChannel(ch);
            bool forward = false;
            bool backward = false;
            if (chMapped > -1) {
                forward = true;
                if (getMappedChannelReverse(chMapped) == ch) {
                    backward = true;
                }
            } else {
                // try to find a backwards mapping, if no forward mapping exists
                for (int ch2 = 0; ch2 < Defaults::PLUGIN_CHANNELS_MAX && !backward; ch2++) {
                    if (getMappedChannelReverse(ch2) == ch) {
                        chMapped = ch2;
                        backward = true;
                    }
                }
            }
            if (chMapped > -1) {
                logln("  " << LogTag::getStrWithLeadingZero(ch) << (backward ? " <" : " -") << "-"
                           << (forward ? "> " : "- ") << LogTag::getStrWithLeadingZero(chMapped));
            }
        }
    }

  private:
    // fixed-size: no allocation or rehash that the audio thread could run into, well above any supported channel count
    static constexpr int MAX_CHANNELS = 256;
    using MapType = std::array<int, MAX_CHANNELS>;
    MapType m_fwdMap, m_revMap;

    // Creates a mapping to copy channels of one buffer to a reduced buffer containing only the active channels provided
    void createMappingInternal(const ChannelSet& activeChannels, bool pluginMode) {
        reset();
        int chSrc = 0, chDst = 0;
        int numChannels = jmin((int)activeChannels.getNumChannelsCombined(), MAX_CHANNELS);
        if (activeChannels.getNumChannels(true)) {  // fx
            MapType *fwdMap, *revMap;
            if (pluginMode) {
                fwdMap = &m_fwdMap;
                revMap = &m_revMap;
            } else {
                // invert directions for the server side
                fwdMap = &m_revMap;
                revMap = &m_fwdMap;
            }
            // input channels exists, so we map from a larger buffer to a smaller buffer and back
            for (; chSrc < numChannels; chSrc++) {
                if (activeChannels.isInputActive(chSrc)) {
                    (*fwdMap)[(size_t)chSrc] = chDst;
                    if (activeChannels.isOutputActive(chSrc)) {
                        // reverse mapping only for active outputs
                        (*revMap)[(size_t)chDst] = chSrc;
                    }
                    chDst++;
                }
            }
        } else {  // inst
            for (; chSrc < numChannels; chSrc++) {
                if (activeChannels.isOutputActive(chSrc)) {
                    if (pluginMode) {
                        // no input channels, we just create a reverse map for the plugin side
                        m_revMap[(size_t)chDst++] = chSrc;
                    } else {
                        // and also invert the direction for the server
                        m_revMap[(size_t)chSrc] = chDst++;
                    }
                }
            }
        }
    }

    template <typename T>
    void mapInternal(const AudioBuffer<T>* src, AudioBuffer<T>* dst, bool reverse) const {
        if (src == dst) {
            return;
        }
        // fixed-size to avoid a heap allocation per audio block; well above any channel count we support
        std::bitset<MAX_CHANNELS> mapped;
        for (int ch = 0; ch < src->getNumChannels(); ch++) {
            int chMapped = reverse ? getMappedChannelReverse(ch) : getMappedChannel(ch);
            if (chMapped > -1) {
                copyChannel(src, ch, dst, chMapped);
                if (chMapped < (int)mapped.size()) {
                    mapped.set((size_t)chMapped);
                }
            }
        }
        // clear any other channel in the dst buffer, that can't be mapped
        for (int ch = 0; ch < dst->getNumChannels(); ch++) {
            if (ch >= (int)mapped.size() || !mapped.test((size_t)ch)) {
                traceln("clearing unmapped channel " << ch);
                dst->clear(ch, 0, dst->getNumSamples());
            }
        }
    }

    int getMappedChannel(int ch) const { return ch >= 0 && ch < MAX_CHANNELS ? m_fwdMap[(size_t)ch] : -1; }

    int getMappedChannelReverse(int ch) const { return ch >= 0 && ch < MAX_CHANNELS ? m_revMap[(size_t)ch] : -1; }

    template <typename T>
    void copyChannel(const AudioBuffer<T>* src, int chSrc, AudioBuffer<T>* dst, int chDst) const {
        traceScope();
        traceln("copying channel " << chSrc << " to " << chDst);
        if (chSrc < 0 || chSrc >= src->getNumChannels()) {
            traceln("channel mapper can't copy ch " << chSrc << " to " << chDst << ": src channel out of range");
            return;
        }
        if (chDst < 0 || chDst >= dst->getNumChannels()) {
            traceln("channel mapper can't copy ch " << chSrc << " to " << chDst << ": dst channel out of range");
            return;
        }
        if (src->getNumSamples() != dst->getNumSamples()) {
            logln("channel mapper can't copy ch " << chSrc << " to " << chDst
                                                  << ": src and dst buffers have different numbers of samples");
            return;
        }
        dst->copyFrom(chDst, 0, *src, chSrc, 0, src->getNumSamples());
    }
};

}  // namespace e47
#endif  // _CHANNELMAPPER_HPP_
