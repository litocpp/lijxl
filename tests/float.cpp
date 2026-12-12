#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

TEST(JxlFloat, PreservesSignedZeroSubnormalsAndFiniteExtremes) {
    struct Sample {
        slice<u8> input;
        u8        bits, exponent;
        u32       smallest, largest;
    };
    constexpr array<Sample, 4> samples {
        Sample { "\xff\x0a\x00\x00\x0a\x70\x22\x80\xe2\x46\x08\x02\x01\x00\x28\x00"
                 "\x4b\x20\x14\x1b\xaa\x0d\x03\x2d\xb2\x2d"_bytes,
                 5_u8,
                 2_u8,
                 0x3e800000_u32,
                 0x40600000_u32 },
        Sample { "\xff\x0a\x00\x00\x0a\xf0\x87\x80\xe2\x46\x08\x02\x01\x00\x44\x00"
                 "\x4b\x20\xa4\x68\x20\x60\x34\x0c\x00\xa0\x05\x00\xf2\xbf\xef\x7f"
                 "\x0f"_bytes,
                 16_u8,
                 5_u8,
                 0x33800000_u32,
                 0x477fe000_u32 },
        Sample { "\xff\x0a\x00\x00\x0a\xf0\xe7\x80\xe2\x46\x08\x02\x01\x00\x44\x00"
                 "\x4b\x20\xa4\x68\x20\x60\x34\x0c\x00\xa0\x05\x00\xf2\xf7\xef\xef"
                 "\x0f"_bytes,
                 16_u8,
                 8_u8,
                 0x00010000_u32,
                 0x7f7f0000_u32 },
        Sample { "\xff\x0a\x00\x00\x0a\xf0\xef\x80\xe2\x46\x08\x02\x01\x00\x60\x00"
                 "\x4b\x20\x2c\xd0\x80\x90\x81\x86\xff\xff\xff\xff\xba\xff\xff\xff"
                 "\xbf\xff\xff\xbf\xbf\x00\x00\x00"_bytes,
                 32_u8,
                 8_u8,
                 0x00000001_u32,
                 0x7f7fffff_u32 },
    };
    for (const auto& sample : samples) {
        auto decoder = lijxl::Decoder::open(sample.input).unwrap();
        EXPECT_EQ(decoder.info().bits_per_sample, sample.bits);
        EXPECT_EQ(decoder.info().exponent_bits_per_sample, sample.exponent);
        EXPECT_TRUE(decoder.info().pixel_format() == licolor::PixelFormat::Gray16);
        auto frame = decoder.next_frame_f32().unwrap().unwrap();
        ASSERT_EQ(frame.channels, 1_usize);
        ASSERT_EQ(frame.samples.len(), 6_usize);
        EXPECT_EQ(frame.samples[0_usize].to_bits(), 0_u32);
        EXPECT_EQ(frame.samples[1_usize].to_bits(), 0x80000000_u32);
        EXPECT_EQ(frame.samples[2_usize].to_bits(), sample.smallest);
        EXPECT_EQ(frame.samples[3_usize].to_bits(), sample.smallest | 0x80000000_u32);
        EXPECT_EQ(frame.samples[4_usize].to_bits(), sample.largest);
        EXPECT_EQ(frame.samples[5_usize].to_bits(), sample.largest | 0x80000000_u32);
    }
}

TEST(JxlFloat, PreservesInfinityAndNanPayloadsInHalfPrecision) {
    constexpr auto input   = "\xff\x0a\x00\x00\x06\xf0\x87\x80\xe2\x46\x08\x02\x01\x00\x40\x00"
                             "\x4b\x20\xa4\x69\x18\xe5\x34\x00\xe0\x05\xc0\x47\x80\xaf\x00\x3f"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    auto           frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), 4_usize);
    EXPECT_EQ(frame.samples[0_usize].to_bits(), 0x7f800000_u32);
    EXPECT_EQ(frame.samples[1_usize].to_bits(), 0xff800000_u32);
    EXPECT_EQ(frame.samples[2_usize].to_bits(), 0x7fc02000_u32);
    EXPECT_EQ(frame.samples[3_usize].to_bits(), 0xffc02000_u32);
    auto half_decoder = lijxl::Decoder::open(input).unwrap();
    auto half         = half_decoder.next_frame_f16().unwrap().unwrap();
    ASSERT_EQ(half.samples.len(), 4_usize);
    EXPECT_EQ(half.samples[0_usize], 0x7c00_u16);
    EXPECT_EQ(half.samples[1_usize], 0xfc00_u16);
    EXPECT_EQ(half.samples[2_usize], 0x7e01_u16);
    EXPECT_EQ(half.samples[3_usize], 0xfe01_u16);
}

TEST(JxlFloat, KeepsIndependentColorAlphaAndDepthFormats) {
    // Lossless gray8, half alpha and binary32 depth from libjxl 0.11.2.
    constexpr auto input   = "\x00\x00\x00\x0c\x4a\x58\x4c\x20\x0d\x0a\x87\x0a\x00\x00\x00\x14"
                             "\x66\x74\x79\x70\x6a\x78\x6c\x20\x00\x00\x00\x00\x6a\x78\x6c\x20"
                             "\x00\x00\x00\x09\x6a\x78\x6c\x6c\x0a\x00\x00\x00\x5e\x6a\x78\x6c"
                             "\x63\xff\x0a\x00\x00\x0a\x00\x02\x46\x40\x39\x40\xd1\x22\x08\x40"
                             "\x00\x01\x00\x08\x01\x4b\x12\xc5\x82\x85\x24\xda\xff\xb6\xa1\x82"
                             "\x63\x39\x45\xc4\xf1\x15\xb4\x77\x1b\xbf\x4e\x74\x81\x28\x00\xd0"
                             "\x59\x83\x10\xfb\xc8\x5d\xfa\xa6\x07\x69\x01\x40\xa1\xfc\x03\x30"
                             "\xfe\xff\xfd\xeb\x00\x38\xe1\x1c\x18\x7e\x4e\x90\x5c\xfe\xba\x3e"
                             "\x53\x83\x2a\x4d\x02\x62\x02"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    EXPECT_EQ(decoder.info().bits_per_sample, 8_u8);
    EXPECT_EQ(decoder.info().exponent_bits_per_sample, 0_u8);
    EXPECT_EQ(decoder.info().alpha_bits_per_sample, 16_u8);
    EXPECT_EQ(decoder.info().alpha_exponent_bits_per_sample, 5_u8);
    const auto channels = decoder.extra_channels();
    ASSERT_EQ(channels.len(), 2_usize);
    EXPECT_EQ(channels[0_usize].exponent_bits_per_sample, 5_u8);
    EXPECT_TRUE(channels[1_usize].type == lijxl::ExtraChannelType::Depth);
    EXPECT_EQ(channels[1_usize].bits_per_sample, 32_u8);
    EXPECT_EQ(channels[1_usize].exponent_bits_per_sample, 8_u8);

    auto frame = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.channels, 3_usize);
    ASSERT_EQ(frame.samples.len(), 18_usize);
    EXPECT_EQ(frame.samples[4_usize], f32(.25f));
    EXPECT_EQ(frame.samples[5_usize].to_bits(), 0x80000000_u32);
    EXPECT_EQ(frame.samples[7_usize], f32(.5f));
    EXPECT_EQ(frame.samples[11_usize], f32(-.5f));
    EXPECT_EQ(frame.samples[14_usize], f32(2.f));
    EXPECT_EQ(frame.samples[17_usize], f32(-3.f));

    auto half_decoder = lijxl::Decoder::open(input, { .max_output_bytes = 36_usize }).unwrap();
    auto half         = half_decoder.next_frame_f16().unwrap().unwrap();
    ASSERT_EQ(half.samples.len(), 18_usize);
    EXPECT_EQ(half.samples[4_usize], 0x3400_u16);
    EXPECT_EQ(half.samples[5_usize], 0x8000_u16);
    EXPECT_EQ(half.samples[11_usize], 0xb800_u16);
    EXPECT_EQ(half.samples[14_usize], 0x4000_u16);
    EXPECT_EQ(half.samples[17_usize], 0xc200_u16);
    EXPECT_TRUE(half_decoder.next_frame_f32().unwrap().is_none());
    auto single_decoder = lijxl::Decoder::open(input, { .max_output_bytes = 36_usize }).unwrap();
    EXPECT_TRUE(single_decoder.next_frame_f32().unwrap_err().is_LimitExceeded());

    auto integer = lijxl::decode(input).unwrap();
    EXPECT_TRUE(integer.pixels.format() == licolor::PixelFormat::GrayAlpha16);
    EXPECT_EQ(integer.pixels.bytes(),
              "\x00\x00\x00\x00\x01\x01\x40\x00\xfe\xfe\x80\x00"
              "\x97\x97\xbf\xff\x20\x20\xff\xff\xff\xff\x00\x00"_bytes);
    ASSERT_EQ(integer.extra_planes.len(), 1_usize);
    const auto& depth = integer.extra_planes[0_usize];
    EXPECT_EQ(depth.channel_index, 1_usize);
    EXPECT_TRUE(depth.pixels.format() == licolor::PixelFormat::Gray16);
    EXPECT_EQ(depth.pixels.bytes(), "\x00\x00\x00\x00\xff\xff\x00\x00\xff\xff\x00\x00"_bytes);
}

TEST(JxlFloat, ScalesWideIntegersBeforeLosingTheLowBits) {
    // At 31 bits the two values straddling the midpoint both round to 0.5f.
    constexpr auto wide17 = "\xff\x0a\x00\x00\x0c\x60\x08\x28\x6e\x04\x08\x02\x01\x00\x50\x00"
                            "\x4b\x20\x24\x69\x20\xa2\x34\x28\xff\xff\x01\x00\x2c\x00\x60\xfe"
                            "\xff\xfb\xff\x07"_bytes;
    constexpr auto wide31 = "\xff\x0a\x00\x00\x0c\x60\x0f\x28\x6e\x04\x08\x02\x01\x00\x74\x00"
                            "\x4b\x20\x2c\xd0\x80\xf0\x81\x06\xe5\xff\xff\xff\x0f\x00\x00\x00"
                            "\x58\x00\x00\x00\x30\xff\xff\xff\x7f\xff\xff\xff\x3f"_bytes;
    constexpr auto pixels = "\x00\x00\x00\x00\x7f\xff\x80\x00\x80\x00\xff\xff\xff\xff"_bytes;
    auto           lower  = lijxl::decode(wide17).unwrap();
    auto           upper  = lijxl::decode(wide31).unwrap();
    EXPECT_EQ(lower.header.bits_per_sample, 17_u8);
    EXPECT_EQ(upper.header.bits_per_sample, 31_u8);
    EXPECT_EQ(upper.header.exponent_bits_per_sample, 0_u8);
    EXPECT_EQ(lower.pixels.bytes(), pixels);
    EXPECT_EQ(upper.pixels.bytes(), pixels);
    auto decoder = lijxl::Decoder::open(wide31).unwrap();
    auto frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), 7_usize);
    EXPECT_EQ(frame.samples[1_usize].to_bits(), 0x30000000_u32);
    EXPECT_EQ(frame.samples[2_usize], f32(.5f));
    EXPECT_EQ(frame.samples[3_usize], f32(.5f));
    EXPECT_EQ(frame.samples[6_usize], f32(1.f));
}

TEST(JxlFloat, RejectsInvalidSampleLayouts) {
    constexpr array<slice<u8>, 5> invalid {
        "\xff\x0a\x00\x00\x00\xf0\x07\x80\xe2\x46\x08"_bytes,
        "\xff\x0a\x00\x00\x00\xf0\x07\x81\xe2\x46\x08"_bytes,
        "\xff\x0a\x00\x00\x00\x70\xc4\x80\xe2\x46\x08"_bytes,
        "\xff\x0a\x00\x00\x00\xf0\xcf\x80\xe2\x46\x08"_bytes,
        "\xff\x0a\x00\x00\x00\xe0\x0f\x28\x6e\x04\x08"_bytes,
    };
    for (auto input : invalid)
        EXPECT_TRUE(lijxl::Decoder::open(input).unwrap_err().is_InvalidData());
}
