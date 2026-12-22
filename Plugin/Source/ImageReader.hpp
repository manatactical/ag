/*
 * Copyright (c) 2020 Andreas Pohl
 * Licensed under MIT (https://github.com/apohl79/audiogridder/blob/master/COPYING)
 *
 * Author: Andreas Pohl
 *
 * Based on https://github.com/mjansson/mdns
 */

#ifndef ImageReader_hpp
#define ImageReader_hpp

#include <JuceHeader.h>
#include "Utils.hpp"
#include "ImageDiff.hpp"

namespace e47 {

class ImageReader : public LogTagDelegate {
  public:
    // larger frames are rejected, a broken or hostile header must not make us allocate gigabytes
    static constexpr int MAX_DIMENSION = 8192;

    // Decodes a WebP, PNG (full or delta) or JPEG frame. A returned image is never modified again, so it can be handed
    // to the message thread without copying. Returns nullptr if the frame can't be decoded.
    std::shared_ptr<Image> read(const char* data, size_t size);

    // The size in the header of a PNG or JPEG frame, {0, 0} if there is none
    static Point<int> getImageSize(const uint8_t* data, size_t size);

  private:
    std::shared_ptr<Image> m_image;

    std::shared_ptr<Image> readWebP(const uint8_t* data, size_t size);
};

}  // namespace e47

#endif /* ImageReader_hpp */
