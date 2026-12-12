#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

// One explicit RGB entry followed by an implicit delta and both color cubes.
TEST(JxlHighDepth, LimitsOnlyImplicitPaletteValuesAtThirtyOneBits) {
    constexpr auto input   = "\xff\x0a\x00\x00\x08\x60\x0f\x12\x08\x02\x01\x00\x88\x00\x4b\x20"
                             "\xac\x0f\xc0\xc1\xfd\xff\xff\xff\xff\xff\xff\xff\x5f\x20\x02\x80"
                             "\xc0\xff\xff\xff\x1f\x00\x00\x00\x00\x00\x00\x0a\x21\x00\xa4\x1e"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    auto           frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), 15_usize);
    EXPECT_EQ(frame.samples[0_usize], f32(1.f));
    EXPECT_EQ(frame.samples[1_usize], f32(.5f));
    EXPECT_EQ(frame.samples[2_usize], f32(0.f));
    constexpr array<u32, 4> implicit {
        0x39000000_u32, 0x3a800000_u32, 0x3bdfffff_u32, 0x3bffffff_u32
    };
    for (usize i {}; i < 12_usize; ++i)
        EXPECT_EQ(frame.samples[i + 3_usize].to_bits(), implicit[i / 3_usize]);
}

TEST(JxlHighDepth, RestoresFloatPaletteBitsBeforeInterpretingSamples) {
    constexpr auto input   = "\xff\x0a\x00\x00\x08\x90\x83\x04\x08\x02\x01\x00\x98\x00\x4b\x20"
                             "\xac\x0f\xc0\xc1\xfd\xff\xff\xff\xff\xff\xff\xff\x5f\x20\x02\x00"
                             "\x1f\x00\x00\xe0\x0f\xfe\xff\xff\x01\xc1\xff\xff\xff\x1f\x80\x42"
                             "\x08\x00\xa9\x07"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    auto           frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), 15_usize);
    EXPECT_EQ(frame.samples[0_usize], f32(1.f));
    EXPECT_EQ(frame.samples[1_usize], f32(-1.f));
    EXPECT_EQ(frame.samples[2_usize].to_bits(), 0x80000000_u32);
    constexpr array<u32, 4> implicit {
        0x00040000_u32, 0x00200000_u32, 0x00dfffff_u32, 0x00ffffff_u32
    };
    for (usize i {}; i < 12_usize; ++i)
        EXPECT_EQ(frame.samples[i + 3_usize].to_bits(), implicit[i / 3_usize]);
}

TEST(JxlHighDepth, WrapsReversibleColorStepsOnFloatBitPatterns) {
    constexpr auto input = "\xff\x0a\x00\x00\x04\x90\x83\x04\x08\x02\x01\x00\xe4\x00\x4b\x20"
                           "\xac\x0f\xc0\xc1\xfd\xff\xff\xff\xff\xff\xff\xff\x1f\x80\xe0\xff"
                           "\xff\x17\x1c\x00\x00\x00\x7d\x83\x00\x00\x60\x40\xf0\xff\xff\x0f"
                           "\xf0\xff\xff\xff\x7d\x73\x00\x00\x20\x00\x00\x00\xfc\x05\xff\xff"
                           "\x7f\xc0\xc0\xff\xff\xef\x0f"_bytes;
    constexpr array<u32, 9> expected { 0x3f800000_u32, 0xbf800000_u32, 0x80000000_u32,
                                       0x80000000_u32, 0x3f800000_u32, 0xbf800000_u32,
                                       0x7f7fffff_u32, 0xff7fffff_u32, 0x80000001_u32 };
    auto                    decoder = lijxl::Decoder::open(input).unwrap();
    auto                    frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), expected.len());
    for (usize i {}; i < expected.len(); ++i) EXPECT_EQ(frame.samples[i].to_bits(), expected[i]);
}

TEST(JxlHighDepth, UsesWideTendencyBetweenThirtyOneBitAverages) {
    constexpr auto input   = "\xff\x0a\x00\x00\x0a\x60\x0f\x12\x08\x02\x01\x00\xa8\x00\x4b\x20"
                             "\xac\x0f\xc0\xc1\xfd\xff\xff\xff\xff\xff\xff\xff\x9f\xc1\x80\x00"
                             "\x00\x00\x00\x1c\x00\x00\x00\x00\x3c\x00\x00\x00\x00\x00\x00\x00"
                             "\x00\x00\x00\x00\x00\x00\x00\x00"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    auto           frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), 18_usize);
    EXPECT_EQ(frame.samples[6_usize], f32(.609375f));
    EXPECT_EQ(frame.samples[9_usize], f32(.390625f));
}
