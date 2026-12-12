#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
// Coalesced libjxl 0.11 output. The middle layer in timeline has zero duration.
constexpr auto timeline = "\xff\x0a\x08\x40\xc1\xbf\xd4\x01\x80\x5a\x04\xc5\x2d\x01\x08\x04"
                          "\x11\x0c\x08\x04\x48\x65\x96\x26\x37\x47\x07\x00\x34\x00\x4b\x18"
                          "\x8b\x15\x42\x39\xdd\x0f\x43\xd3\x7b\x31\x0a\x08\x24\x02\x00\x10"
                          "\x40\x00\x01\x00\x00\x00\xc0\x0c\x2d\x8d\x8c\xac\xcc\x0d\x00\x20"
                          "\x00\x4b\x18\x8b\x15\x42\x39\x3e\x38\x08\x24\x01\x00\x20\x80\x40"
                          "\x9a\x60\x30\x20\x10\x30\x62\x0b\x9b\xa3\x03\x00\x34\x00\x4b\x18"
                          "\x8b\x15\x52\x5c\xae\x25\x0f\x74\xcd\xa2\x0d"_bytes;
constexpr auto rotate   = "\xff\x0a\x08\x70\xcb\xbf\xd4\x01\x80\x1a\xac\x09\x08\x10\xe0\x80"
                          "\x00\x00\xec\x00\x4b\x18\x8b\x15\x52\x5c\x77\x77\xb2\x76\xac\xf6"
                          "\x48\x92\x43\x3b\x46\x59\xa4\xe6\x72\x01\x41\x00\x6c\x9b\x99\x78"
                          "\xdd\xf3\xf5\x09\x45\x52\x98\x9e\xf6\x30\x3e\xa1\xa8\xc3\x07\x96"
                          "\xaf\xda\x8a\xdf\x8c\x74\x64\x2f\xab\x5b\x91\x10\x98\x23\x10\x08"
                          "\x90\x04\x10\xc0\x00\x02\x44\x2a\x10\x00\xbc\x00\x4b\x18\x8b\x15"
                          "\x52\x5c\x57\xb7\xf9\xcc\x23\x2f\x0b\x82\x08\xd9\x51\x20\x21\x74"
                          "\x7b\x01\x31\x00\x92\xe9\x40\xe9\x77\xc7\x9a\x45\x66\x7f\xb4\xd5"
                          "\x72\xd3\xcb\x4a\x57\x4e\x88\x85\xb4\x41\x00\x08\x90\x08\x20\xc0"
                          "\x00\x02\x52\x29\x01\x00\xc8\x00\x4b\x18\x8b\x15\x52\x5c\xd3\xbc"
                          "\x95\x8c\x7a\xf6\xeb\x59\x12\x69\x9b\x71\xb7\x0b\x88\x01\x10\xe2"
                          "\xf0\x63\x57\xe3\x71\x85\x49\x32\xe1\xb2\xb2\x98\x3b\xe5\x3b\x02"
                          "\x4f\xae\x60\x72\x11\x37\x16\xa9\xbd\x09"_bytes;
constexpr auto rotated_pixels =
    "\x56\x8b\xc0\x06\x13\x48\x7d\xb2\x73\xa8\xdd\x23\x30\x65\x9a\xcf"
    "\x90\xc5\x0b\x40\x4d\x82\xb7\xec\xad\xe2\x28\x5d\x6a\x9f\xd4\x1a"
    "\x56\x8b\xc0\x06\x9c\xd1\x17\x4c\x73\xa8\xdd\x23\xb9\xee\x34\x69"
    "\x90\xc5\x0b\x40\x4d\x82\xb7\xec\xad\xe2\x28\x5d\x6a\x9f\xd4\x1a"
    "\x56\x8b\xc0\x06\x9c\xd1\x17\x4c\x6d\xa2\xd7\x35\xb9\xee\x34\x69"
    "\x89\xbe\x7a\x65\x4d\x82\xb7\xec\xa5\xda\x20\x8f\x6a\x9f\xd4\x1a"_bytes;

constexpr auto first_pixels = "\x13\x30\x4d\x56\x73\x90"_bytes;
constexpr auto last_pixels  = "\x95\x3c\x4d\xff\x73\x90"_bytes;
} // namespace

TEST(JxlAnimation, ReadsTimebaseAndReturnsOnlyDisplayedFrames) {
    auto        decoder = lijxl::Decoder::open(timeline).unwrap();
    const auto& clock   = decoder.info().animation;
    ASSERT_TRUE(clock.is_some());
    EXPECT_EQ(clock->ticks_per_second_numerator, 60000_u32);
    EXPECT_EQ(clock->ticks_per_second_denominator, 1001_u32);
    EXPECT_EQ(clock->loops, 3_u32);
    EXPECT_TRUE(clock->have_timecodes);
    auto first = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(first.info.name.as_slice(), "first"_bytes);
    EXPECT_EQ(first.info.duration, 1_u32);
    EXPECT_EQ(first.info.timecode, 0x01020304_u32);
    EXPECT_FALSE(first.info.is_last);
    auto moved = rstd::move(decoder);
    EXPECT_TRUE(decoder.next_frame().unwrap_err().is_InvalidState());
    auto last = moved.next_frame().unwrap().unwrap();
    EXPECT_EQ(last.info.duration, 9_u32);
    EXPECT_EQ(last.info.timecode, 0x01020306_u32);
    EXPECT_EQ(last.info.name.as_slice(), "last"_bytes);
    EXPECT_TRUE(last.info.is_last);
    EXPECT_TRUE(moved.next_frame().unwrap().is_none());
    EXPECT_TRUE(moved.next_frame().unwrap().is_none());
    EXPECT_EQ(last.pixels.bytes(), last_pixels);
    EXPECT_EQ(first.pixels.bytes(), first_pixels);
}

TEST(JxlAnimation, SingleImageDecodeConsumesTheNextVisibleFrame) {
    auto image = lijxl::decode(timeline).unwrap();
    EXPECT_TRUE(image.header.animation.is_some());
    EXPECT_FALSE(image.frame.is_last);
    EXPECT_EQ(image.frame.name.as_slice(), "first"_bytes);
    EXPECT_EQ(image.pixels.bytes(), first_pixels);
    auto decoder = lijxl::Decoder::open(timeline).unwrap();
    ASSERT_TRUE(decoder.next_frame().unwrap().is_some());
    auto last = rstd::move(decoder).decode().unwrap();
    EXPECT_EQ(last.pixels.bytes(), last_pixels);
    EXPECT_TRUE(last.frame.is_last);
}

TEST(JxlAnimation, CompositesBeforeOrientationAndDisplaysZeroDurationFinalFrame) {
    auto decoder = lijxl::Decoder::open(rotate).unwrap();
    EXPECT_EQ(decoder.info().width, 2_u32);
    EXPECT_EQ(decoder.info().height, 4_u32);
    EXPECT_EQ(decoder.info().source_orientation, 6_u8);
    constexpr array<u32, 3> durations { 3_u32, 10_u32, 0_u32 };
    for (usize i {}; i < durations.len(); ++i) {
        auto frame = decoder.next_frame().unwrap().unwrap();
        EXPECT_EQ(frame.info.duration, durations[i]);
        EXPECT_EQ(frame.pixels.bytes(), rotated_pixels.subslice(i * 32_usize, 32_usize));
    }
    EXPECT_TRUE(decoder.next_frame().unwrap().is_none());
}

TEST(JxlAnimation, SharesTimelineAndOrientationAcrossOutputFormats) {
    auto decoder = lijxl::Decoder::open(rotate).unwrap();
    auto first   = decoder.next_frame_f32().unwrap().unwrap();
    auto second  = decoder.next_frame().unwrap().unwrap();
    auto last    = decoder.next_frame_f32().unwrap().unwrap();
    EXPECT_EQ(first.width, 2_u32);
    EXPECT_EQ(first.height, 4_u32);
    EXPECT_EQ(first.channels, 4_usize);
    EXPECT_EQ(first.info.duration, 3_u32);
    EXPECT_EQ(second.pixels.bytes(), rotated_pixels.subslice(32_usize, 32_usize));
    EXPECT_TRUE(last.info.is_last);
    EXPECT_TRUE(decoder.next_frame().unwrap().is_none());
    ASSERT_EQ(first.samples.len(), 32_usize);
    ASSERT_EQ(last.samples.len(), 32_usize);
    for (usize i {}; i < first.samples.len(); ++i) {
        EXPECT_EQ((first.samples[i] * f32(255.f)).round_ties_even().as_cast<u8>(),
                  rotated_pixels[i]);
        EXPECT_EQ((last.samples[i] * f32(255.f)).round_ties_even().as_cast<u8>(),
                  rotated_pixels[i + 64_usize]);
    }
}

TEST(JxlAnimation, CountsHiddenFramesAndStopsAfterAnError) {
    auto decoder = lijxl::Decoder::open(timeline, { .max_frames = 2_usize }).unwrap();
    ASSERT_TRUE(decoder.next_frame().unwrap().is_some());
    EXPECT_TRUE(decoder.next_frame().unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(decoder.next_frame().unwrap_err().is_InvalidState());
    EXPECT_TRUE(decoder.info().animation.is_some());
    auto exact =
        lijxl::Decoder::open(timeline, { .max_output_bytes = 6_usize, .max_frames = 3_usize })
            .unwrap();
    ASSERT_TRUE(exact.next_frame().unwrap().is_some());
    ASSERT_TRUE(exact.next_frame().unwrap().is_some());
    EXPECT_TRUE(exact.next_frame().unwrap().is_none());
}

TEST(JxlAnimation, ReportsTruncationAndTrailingBytesAtTheAffectedFrame) {
    auto truncated =
        lijxl::Decoder::open(timeline.subslice(0_usize, timeline.len() - 1_usize)).unwrap();
    auto first = truncated.next_frame().unwrap().unwrap();
    EXPECT_TRUE(truncated.next_frame().unwrap_err().is_UnexpectedEof());
    EXPECT_EQ(first.pixels.bytes(), first_pixels);
    Vec<u8> bad;
    bad.extend_from_slice(timeline);
    bad.push(0_u8);
    auto trailing = lijxl::Decoder::open(bad.as_slice()).unwrap();
    ASSERT_TRUE(trailing.next_frame().unwrap().is_some());
    EXPECT_TRUE(trailing.next_frame().unwrap_err().is_InvalidData());
}

TEST(JxlAnimation, ReleasesReferencesAtEndAndKeepsReturnedPixelsAlive) {
    using rstd::alloc::SharedAllocator;
    auto budget  = rstd::alloc::BudgetAllocator<>::try_make(1048576_usize).unwrap();
    auto decoder = lijxl::Decoder::open(rotate, {}, SharedAllocator::make(budget.clone())).unwrap();
    const auto baseline = budget.statistics().live_bytes;
    auto       first    = decoder.next_frame().unwrap().unwrap();
    EXPECT_TRUE(budget.statistics().live_bytes > baseline);
    ASSERT_TRUE(decoder.next_frame().unwrap().is_some());
    ASSERT_TRUE(decoder.next_frame().unwrap().is_some());
    EXPECT_EQ(budget.statistics().live_bytes, baseline);
    EXPECT_EQ(first.pixels.bytes(), rotated_pixels.subslice(0_usize, 32_usize));
}

TEST(JxlAnimation, SeeksAcrossHiddenFramesAndExposesUnblendedLayers) {
    auto decoder = lijxl::Decoder::open(timeline).unwrap();
    EXPECT_EQ(decoder.loop_count(), 3_u32);
    EXPECT_EQ(decoder.info().animation->milliseconds(1_u32).unwrap(), 17_u32);
    EXPECT_TRUE(decoder.seek_frame(1_usize).unwrap());
    EXPECT_EQ(decoder.frame_index(), 1_usize);
    auto last = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(last.pixels.bytes(), last_pixels);
    EXPECT_FALSE(decoder.seek_frame(2_usize).unwrap());
    EXPECT_TRUE(decoder.seek_frame(0_usize).unwrap());
    EXPECT_EQ(decoder.skip_frames(9_usize).unwrap(), 2_usize);
    decoder.rewind().unwrap();
    auto first = decoder.next_layer().unwrap().unwrap();
    EXPECT_EQ(first.pixels.bytes(), first_pixels);
    auto hidden = decoder.next_layer().unwrap().unwrap();
    EXPECT_EQ(hidden.info.name.as_slice(), "hidden"_bytes);
    EXPECT_EQ(hidden.info.duration, 0_u32);
    ASSERT_TRUE(hidden.info.layer.is_some());
    EXPECT_EQ(hidden.info.layer->width, hidden.pixels.width());
    EXPECT_EQ(decoder.frame_index(), 1_usize);
    auto composed = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(composed.pixels.bytes(), last_pixels);
}

TEST(JxlAnimation, ReadsRawOrientationAndCroppedRotatedFrames) {
    auto decoder = lijxl::Decoder::open(rotate, {}, {}, { .keep_orientation = true }).unwrap();
    EXPECT_EQ(decoder.info().width, 4_u32);
    EXPECT_EQ(decoder.info().height, 2_u32);
    EXPECT_EQ(decoder.info().source_orientation, 6_u8);
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes().subslice(0_usize, 4_usize),
              rotated_pixels.subslice(4_usize, 4_usize));
    decoder.rewind().unwrap();
    decoder
        .set_output({ .region     = Some(lijxl::PixelRegion { 1_u32, 0_u32, 1_u32, 4_u32 }),
                      .downsample = 2_u32 })
        .unwrap();
    auto sampled = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(sampled.pixels.bytes(), "\x13\x48\x7d\xb2\x4d\x82\xb7\xec"_bytes);
}
