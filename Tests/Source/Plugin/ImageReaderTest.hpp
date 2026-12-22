#ifndef _IMAGEREADERTEST_HPP_
#define _IMAGEREADERTEST_HPP_

#include <JuceHeader.h>
#include <webp/encode.h>

#include "ImageReader.hpp"

namespace e47 {

class ImageReaderTest : public UnitTest {
  public:
    ImageReaderTest() : UnitTest("ImageReader") {}

    void runTest() override {
        const int w = 37, h = 21;  // odd sizes, the image line stride may be padded
        std::vector<uint8_t> px((size_t)(w * h * 4));
        Random rnd(1);
        for (size_t i = 0; i < px.size(); i++) {
            px[i] = i % 4 == 3 ? 255 : (uint8_t)rnd.nextInt(256);
        }
        uint8_t* webp = nullptr;
        auto size = WebPEncodeLosslessBGRA(px.data(), w, h, w * 4, &webp);
        auto* data = reinterpret_cast<const char*>(webp);

        LogTag tag("test");
        ImageReader reader;
        reader.setLogTagSource(&tag);

        beginTest("WebP round trip");
        auto img = reader.read(data, size);
        expect(nullptr != img);
        if (nullptr != img) {
            expectEquals(img->getWidth(), w);
            expectEquals(img->getHeight(), h);
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    auto* p = &px[(size_t)(y * w + x) * 4];
                    expect(img->getPixelAt(x, y) == Colour(p[2], p[1], p[0]));
                }
            }
        }

        beginTest("every frame gets its own image");
        auto img2 = reader.read(data, size);
        expect(nullptr != img2 && img2 != img);

        beginTest("broken frames fail cleanly");
        expect(nullptr == reader.read(data, size / 2));
        expect(nullptr == reader.read(data, 12));
        expect(nullptr == reader.read("RIFFgarbage!", 12));
        expect(nullptr == reader.read("garbage", 7));
        expect(nullptr == reader.read(nullptr, 0));
        expect(nullptr != reader.read(data, size));

        WebPFree(webp);

        beginTest("a PNG delta does not modify the previous image");
        Image full(Image::ARGB, 4, 4, true), delta(Image::ARGB, 4, 4, true);
        full.clear(full.getBounds(), Colours::red);
        delta.setPixelAt(1, 1, Colours::blue);
        auto toPng = [](const Image& i) {
            MemoryOutputStream mos;
            PNGImageFormat().writeImageToStream(i, mos);
            return mos.getMemoryBlock();
        };
        auto pngFull = toPng(full);
        auto pngDelta = toPng(delta);
        auto first = reader.read(static_cast<const char*>(pngFull.getData()), pngFull.getSize());
        auto second = reader.read(static_cast<const char*>(pngDelta.getData()), pngDelta.getSize());
        expect(nullptr != first && nullptr != second);
        if (nullptr != first && nullptr != second) {
            expect(first->getPixelAt(1, 1) == Colours::red);
            expect(second->getPixelAt(1, 1) == Colours::blue);
            expect(second->getPixelAt(0, 0) == Colours::red);
        }

        beginTest("frames with a too large size in the header are rejected before decoding");
        auto sizeOf = [](const void* d, size_t s) {
            return ImageReader::getImageSize(static_cast<const uint8_t*>(d), s);
        };
        expect(sizeOf(pngFull.getData(), pngFull.getSize()) == Point<int>(4, 4));
        const uint8_t hugePng[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0,    0,    0, 13,
                                   'I',  'H', 'D', 'R', 0,    1,    0,    0,    0x7f, 0xff, 0, 0};
        expect(sizeOf(hugePng, sizeof(hugePng)) == Point<int>(65536, 0x7fff0000));
        expect(sizeOf(hugePng, sizeof(hugePng) - 1) == Point<int>());
        expect(nullptr == reader.read(reinterpret_cast<const char*>(hugePng), sizeof(hugePng)));

        MemoryOutputStream jpeg;
        JPEGImageFormat().writeImageToStream(Image(Image::RGB, 40, 24, true), jpeg);
        expect(sizeOf(jpeg.getData(), jpeg.getDataSize()) == Point<int>(40, 24));
        for (size_t len = 0; len < jpeg.getDataSize(); len++) {
            // every truncated header is either unknown or right
            MemoryBlock cut(jpeg.getData(), len);
            auto dim = sizeOf(cut.getData(), len);
            expect(dim == Point<int>() || dim == Point<int>(40, 24));
        }
        expect(nullptr != reader.read(static_cast<const char*>(jpeg.getData()), jpeg.getDataSize()));
        const uint8_t hugeJpeg[] = {0xff, 0xd8, 0xff, 0xc0, 0, 17, 8, 0xff, 0xff, 0xff, 0xff};
        expect(sizeOf(hugeJpeg, sizeof(hugeJpeg)) == Point<int>(65535, 65535));
        expect(nullptr == reader.read(reinterpret_cast<const char*>(hugeJpeg), sizeof(hugeJpeg)));
    }
};

static ImageReaderTest imageReaderTest;

}  // namespace e47

#endif  // _IMAGEREADERTEST_HPP_
