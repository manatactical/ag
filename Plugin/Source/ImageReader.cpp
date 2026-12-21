/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 *
 * Based on https://github.com/mjansson/mdns
 */

#include "ImageReader.hpp"
#include "ImageDiff.hpp"

#include <webp/decode.h>

namespace e47 {

std::shared_ptr<Image> ImageReader::read(const char* data, size_t size) {
    traceScope();
    if (nullptr == data) {
        return nullptr;
    }

    std::shared_ptr<Image> img;
    if (size > 4 && data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F') {
        img = readWebP(reinterpret_cast<const uint8_t*>(data), size);
    } else if (size > 3 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
        img = std::make_shared<Image>(PNGImageFormat::loadFrom(data, size));
        if (img->isValid() && nullptr != m_image && m_image->getBounds() == img->getBounds()) {
            // the previous frame may still be on screen, so apply the delta to a copy
            auto next = std::make_shared<Image>(m_image->createCopy());
            ImageDiff::applyDelta(*next, *img);
            img = next;
        }
    } else {
        img = std::make_shared<Image>(JPEGImageFormat::loadFrom(data, size));
    }

    if (nullptr == img || !img->isValid()) {
        logln("failed to decode screen frame of " << size << " bytes");
        return nullptr;
    }

    m_image = img;
    return img;
}

std::shared_ptr<Image> ImageReader::readWebP(const uint8_t* data, size_t size) {
    WebPBitstreamFeatures features;
    if (WebPGetFeatures(data, size, &features) != VP8_STATUS_OK || features.width > MAX_DIMENSION ||
        features.height > MAX_DIMENSION) {
        return nullptr;
    }

    auto img = std::make_shared<Image>(Image::ARGB, features.width, features.height, false);
    Image::BitmapData bd(*img, Image::BitmapData::writeOnly);
    // BGRA is the memory layout of juce::PixelARGB on little endian machines
    if (nullptr == WebPDecodeBGRAInto(data, size, bd.data, (size_t)bd.lineStride * (size_t)bd.height, bd.lineStride)) {
        return nullptr;
    }

    // juce expects premultiplied alpha, screen frames are normally opaque
    if (features.has_alpha) {
        for (int y = 0; y < bd.height; y++) {
            for (int x = 0; x < bd.width; x++) {
                reinterpret_cast<PixelARGB*>(bd.getPixelPointer(x, y))->premultiply();
            }
        }
    }

    return img;
}

}  // namespace e47
