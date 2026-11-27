#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "core/PlanarSpscRingBuffer.h"
#include "core/RtAudioSafety.h"

TEST_CASE("PlanarSpscRingBuffer wrap-around and integrity across 16 channels", "[core][spsc]") {
    constexpr uint32_t kCh = 16;
    constexpr uint32_t kCap = 256;
    daw::core::PlanarSpscRingBuffer ring;
    ring.prepare(kCh, kCap);

    REQUIRE(ring.channels() == kCh);
    REQUIRE(ring.capacity() == kCap);

    constexpr uint32_t kChunk = 96;  // non-divisor of 256 -> forces wrap-around every 3 writes
    std::array<std::vector<float>, kCh> srcBufs;
    std::array<std::vector<float>, kCh> dstBufs;
    std::array<const float*, kCh> srcPtrs{};
    std::array<float*, kCh> dstPtrs{};

    for (uint32_t c = 0; c < kCh; ++c) {
        srcBufs[c].resize(kChunk);
        dstBufs[c].resize(kChunk);
        srcPtrs[c] = srcBufs[c].data();
        dstPtrs[c] = dstBufs[c].data();
    }

    uint64_t sampleCounter = 0;
    for (int iter = 0; iter < 40; ++iter) {
        for (uint32_t c = 0; c < kCh; ++c) {
            for (uint32_t i = 0; i < kChunk; ++i) {
                srcBufs[c][i] = static_cast<float>((sampleCounter + i) % 1000) * 0.001f + static_cast<float>(c) * 0.01f;
            }
        }
        REQUIRE(ring.writePlanar(srcPtrs.data(), kCh, kChunk) == kChunk);
        REQUIRE(ring.readPlanar(dstPtrs.data(), kCh, kChunk) == kChunk);

        for (uint32_t c = 0; c < kCh; ++c) {
            for (uint32_t i = 0; i < kChunk; ++i) {
                REQUIRE(dstBufs[c][i] == Catch::Approx(srcBufs[c][i]).margin(1e-6f));
            }
        }
        sampleCounter += kChunk;
    }

    REQUIRE(ring.overruns() == 0);
    REQUIRE(ring.underruns() == 0);
}

TEST_CASE("PlanarSpscRingBuffer zero-fills on underrun and trims excess latency", "[core][spsc]") {
    daw::core::PlanarSpscRingBuffer ring;
    ring.prepare(2, 512);

    std::vector<float> outL(128, 9.0f), outR(128, 9.0f);
    float* outPtrs[2] = {outL.data(), outR.data()};

    REQUIRE(ring.readPlanar(outPtrs, 2, 128) == 0);
    REQUIRE(ring.underruns() == 1);
    for (float v : outL) REQUIRE(v == 0.0f);
    for (float v : outR) REQUIRE(v == 0.0f);

    std::vector<float> inL(300, 0.5f), inR(300, -0.5f);
    const float* inPtrs[2] = {inL.data(), inR.data()};
    REQUIRE(ring.writePlanar(inPtrs, 2, 300) == 300);
    REQUIRE(ring.trimToMaxFill(100) == 200);
    REQUIRE(ring.availableToRead() == 100);
}

TEST_CASE("RT safety sanitizer and broadcast safety ceiling", "[core][rt]") {
    std::vector<float> buf = {
        0.25f,
        std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity(),
        250.0f,
        -0.5f
    };

    const uint32_t bad = daw::core::sanitizeAudioBuffer(buf.data(), static_cast<int>(buf.size()));
    REQUIRE(bad == 4);
    REQUIRE(buf[0] == Catch::Approx(0.25f));
    REQUIRE(buf[1] == 0.0f);
    REQUIRE(buf[2] == 0.0f);
    REQUIRE(buf[3] == 0.0f);
    REQUIRE(buf[4] == 0.0f);
    REQUIRE(buf[5] == Catch::Approx(-0.5f));

    std::vector<float> hot = {5.0f, -5.0f, 0.2f};
    daw::core::applySafetyCeiling(hot.data(), static_cast<int>(hot.size()), 0.94406f);
    REQUIRE(hot[0] <= 0.94407f);
    REQUIRE(hot[1] >= -0.94407f);
    REQUIRE(hot[2] == Catch::Approx(0.2f));
}
