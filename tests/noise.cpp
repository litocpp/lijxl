#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

TEST(JxlNoise, KeepsAlphaAndInterpolatesTheStrengthTable) {
    constexpr auto input = "\xff\x0a\x10\x00\x06\x80\x95\x18\x80\x00\x01\x00\x44\x00\x47\x60"
                           "\xd0\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38\x29\x48\x02\x20\x18"_bytes;
    const auto     image = lijxl::decode(input).unwrap();
    EXPECT_EQ(image.pixels.bytes(),
              "\x90\x9c\x9c\x80\x8e\x98\x98\x80\x77\x70\x70\x80\x73\x69\x69\x80"
              "\x73\x69\x69\x80\x7d\x7a\x7a\x80\x7d\x7b\x7b\x80\x74\x6a\x6a\x80"
              "\x7a\x75\x75\x80\x79\x74\x74\x80\x96\xa7\xa7\x80\x90\x9c\x9c\x80"_bytes);
}

TEST(JxlNoise, MirrorsNarrowRowsAndDiscardsUnusedLanes) {
    constexpr auto column = "\xff\x0a\x30\x00\x00\x80\x48\x18\x20\x10\x00\x44\x00\xff\xff\xff"
                            "\xff\xff\xff\xff\xff\xff\xff\x4b\x38\x29\x48\x02\x20\x18"_bytes;
    constexpr auto weak   = "\xff\x0a\x00\x00\x20\x80\x48\x18\x20\x10\x00\x44\x00\x01\x04\x10"
                            "\x40\x00\x01\x04\x10\x40\x00\x4b\x38\x29\x48\x02\x20\x18"_bytes;
    const auto     image  = lijxl::decode(column).unwrap();
    EXPECT_EQ(image.pixels.bytes(),
              "\x81\x87\x87\x80\x28\x28\x7f\xf8\xf8\x80\x6d\x6d\x80\xe8\xe8\x7f"
              "\x00\x00\x81\xce\xce"_bytes);
    auto       decoder = lijxl::Decoder::open(column).unwrap();
    const auto raw     = decoder.next_frame_f32().unwrap().unwrap();
    EXPECT_TRUE((raw.samples[16_usize] + f32(0.29528993f)).abs() < f32(3e-6f));
    auto       silent = lijxl::Decoder::open(weak).unwrap();
    const auto flat   = silent.next_frame_f32().unwrap().unwrap();
    for (auto sample : flat.samples) EXPECT_EQ(sample, f32(128.0f / 255.0f));
}

TEST(JxlNoise, CrossesGroupEdgesAfterUpsampling) {
    // One coded group expands to nine noise regions with partial right and bottom edges.
    constexpr auto input = "\xff\x0a\x00\x08\x00\x82\x48\x18\x10\x10\x00\x44\x00\x47\x60\xd0"
                           "\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38\x29\x48\x02\x20\x18"_bytes;
    const auto     image = lijxl::decode(input, { .max_working_bytes = 1048576_usize }).unwrap();
    const auto     row   = [&](unsigned x, unsigned y, unsigned count) {
        return image.pixels.bytes().subslice(usize((x + 257 * y) * 3), usize(3 * count));
    };
    EXPECT_EQ(row(0, 0, 3), "\x78\x72\x72\x81\x82\x82\x88\x8e\x8e"_bytes);
    EXPECT_EQ(row(126, 127, 5),
              "\x74\x6a\x6a\x8e\x9a\x9a\x74\x6a\x6a\x89\x91\x91\x72\x67\x67"_bytes);
    EXPECT_EQ(row(126, 128, 5),
              "\x7b\x77\x77\x85\x89\x89\x70\x64\x64\x77\x70\x70\x82\x84\x84"_bytes);
    EXPECT_EQ(row(253, 256, 4), "\x88\x8e\x8e\x7e\x7d\x7d\x80\x81\x81\x78\x72\x72"_bytes);
}

TEST(JxlNoise, AdvancesSeedsForVisibleAndHiddenFrames) {
    // The second displayed frame reuses a noisy reference after a silent hidden frame.
    constexpr auto input    = "\xff\x0a\x10\x00\x06\x08\x02\x10\x13\x18\x20\x10\x00\x00\x44\x00"
                              "\x47\x60\xd0\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38\x29\x48\x02\x20"
                              "\x18\x08\x02\x00\x00\x00\x0c\x00\x4b\x20\x18\x18\x20\x80\x00\x00"
                              "\x44\x00\x47\x60\xd0\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38\x29\x48"
                              "\x02\x20\x18\x08\x42\x05\x00\x00\x0c\x00\x4b\x20\x18\x18\x20\x50"
                              "\x00\x00\x44\x00\x47\x60\xd0\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38"
                              "\x29\x48\x02\x20\x18"_bytes;
    constexpr auto expected = "\x90\x9c\x9c\x8e\x98\x98\x77\x70\x70\x73\x69\x69\x73\x69\x69\x7d"
                              "\x7a\x7a\x7d\x7b\x7b\x74\x6a\x6a\x7a\x75\x75\x79\x74\x74\x96\xa7"
                              "\xa7\x90\x9c\x9c\x79\x74\x74\x79\x73\x73\x8a\x92\x92\x88\x8f\x8f"
                              "\x7f\x7e\x7e\x70\x64\x64\x83\x85\x85\x84\x87\x87\x88\x8f\x8f\x85"
                              "\x89\x89\x6d\x5f\x5f\x8b\x93\x93\x7c\x79\x79\x8a\x92\x92\x76\x6e"
                              "\x6e\x92\xa0\xa0\x8d\x97\x97\x89\x90\x90\x7e\x7c\x7c\x73\x68\x68"
                              "\x74\x6b\x6b\x72\x66\x66\x74\x6b\x6b\x92\x9f\x9f"_bytes;
    auto           decoder  = lijxl::Decoder::open(input).unwrap();
    for (usize i {}; i < 3_usize; ++i) {
        const auto frame = decoder.next_frame().unwrap().unwrap();
        EXPECT_EQ(frame.pixels.bytes(), expected.subslice(i * 36_usize, 36_usize));
    }
    EXPECT_TRUE(decoder.next_frame().unwrap().is_none());
    decoder.rewind().unwrap();
    EXPECT_EQ(decoder.skip_frames(1_usize).unwrap(), 1_usize);
    auto middle = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(middle.pixels.bytes(), expected.subslice(36_usize, 36_usize));
    EXPECT_TRUE(decoder.seek_frame(0_usize).unwrap());
    EXPECT_TRUE(decoder.seek_frame(2_usize).unwrap());
    auto last = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(last.pixels.bytes(), expected.subslice(72_usize, 36_usize));
}

TEST(JxlNoise, ResetsColorCorrelationBetweenVarDctAndModular) {
    // VarDCT sets the base ratios to -0.875 and 1.5. Modular uses 0 and 1.
    constexpr auto input   = "\xff\x0a\x38\x00\x0e\x08\x02\x10\x13\x10\x00\x04\x00\x00\x90\x00"
                             "\x47\x60\xd0\x2d\x40\x0e\x84\x63\x12\x32\xf9\x1f\x01\xb0\x0b\xe0"
                             "\x03\x08\x58\x02\xe1\x1c\xe0\xee\xff\x9f\x71\x16\x60\x00\x20\xfc"
                             "\x50\xf9\xc7\xe1\x18\x20\x50\x00\x00\x44\x00\x47\x60\xd0\x2d\x40"
                             "\x0e\x84\x63\x12\x32\x4b\x38\x29\x48\x02\x20\x18"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    const auto     first   = decoder.next_frame_f32().unwrap().unwrap();
    EXPECT_TRUE((first.samples[0_usize] + f32(0.54479676f)).abs() < f32(3e-6f));
    EXPECT_TRUE((first.samples[2_usize] - f32(1.4157778f)).abs() < f32(3e-6f));
    const auto last = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(last.pixels.bytes().subslice(0_usize, 12_usize),
              "\x8e\x9a\x9a\x7d\x7a\x7a\x7e\x7c\x7c\x98\xab\xab"_bytes);
}

TEST(JxlNoise, PreservesSixteenBitPrecisionAtTheLastGroup) {
    constexpr auto input = "\xff\x0a\x10\x00\x00\xe2\x07\x12\x18\x20\x10\x00\x48\x00\x00\x00"
                           "\x40\x00\x04\x00\x47\x60\xd0\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38"
                           "\x2e\x70\x02\x00\x04\x03\x03\x03"_bytes;
    auto           image = lijxl::decode(input).unwrap();
    EXPECT_TRUE(image.pixels.format() == licolor::PixelFormat::Rgb16);
    const auto pixels = image.pixels.bytes();
    EXPECT_EQ(pixels.subslice(pixels.len() - 18_usize, 18_usize),
              "\x11\xb8\x04\x65\x04\x65\x0e\x2c\x1d\x30\x1d\x30\x11\x15\x08\x5b\x08\x5b"_bytes);
}

TEST(JxlNoise, RejectsTruncatedParameters) {
    constexpr auto input = "\xff\x0a\x10\x00\x04\x80\x48\x18\x20\x10\x00\x24\x00\x47\x60\xd0"
                           "\x2d\x40\x0e\x84\x63\x12"_bytes;
    EXPECT_TRUE(lijxl::decode(input).unwrap_err().is_UnexpectedEof());
}
