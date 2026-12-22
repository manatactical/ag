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
    } else if (auto dim = getImageSize(reinterpret_cast<const uint8_t*>(data), size);
               dim.x <= 0 || dim.y <= 0 || dim.x > MAX_DIMENSION || dim.y > MAX_DIMENSION) {
        // the JUCE decoders allocate what the header says, so check it first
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

Point<int> ImageReader::getImageSize(const uint8_t* data, size_t size) {
    if (size >= 24 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0 && memcmp(data + 12, "IHDR", 4) == 0) {
        // values above INT_MAX become negative, which gets rejected as well
        return {(int)ByteOrder::bigEndianInt(data + 16), (int)ByteOrder::bigEndianInt(data + 20)};
    }
    if (size < 2 || data[0] != 0xff || data[1] != 0xd8) {
        return {};
    }
    // walk the JPEG segments up to the frame header, giving up on anything unusual
    size_t pos = 2;
    while (pos + 4 <= size && data[pos] == 0xff) {
        auto marker = data[pos + 1];
        if (marker == 0xff) {  // fill byte
            pos++;
            continue;
        }
        if (marker < 0xc0 || (marker >= 0xd0 && marker <= 0xda)) {
            break;
        }
        if (marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            if (pos + 9 > size) {
                break;
            }
            return {ByteOrder::bigEndianShort(data + pos + 7), ByteOrder::bigEndianShort(data + pos + 5)};
        }
        pos += 2 + (size_t)ByteOrder::bigEndianShort(data + pos + 2);
    }
    return {};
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
