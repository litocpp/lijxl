#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
using Channel = lijxl::ExtraChannelType;

// libjxl 0.11 streams with explicitly named extra channels.
constexpr auto gray             = "\x00\x00\x00\x0c\x4a\x58\x4c\x20\x0d\x0a\x87\x0a\x00\x00\x00\x14"
                                  "\x66\x74\x79\x70\x6a\x78\x6c\x20\x00\x00\x00\x00\x6a\x78\x6c\x20"
                                  "\x00\x00\x00\x09\x6a\x78\x6c\x6c\x0a\x00\x00\x00\x4c\x6a\x78\x6c"
                                  "\x63\xff\x0a\x08\x40\x40\x90\x1f\x0a\x3d\x06\x28\xda\x50\xdc\x08"
                                  "\x08\x40\x00\x01\x00\xb8\x00\x4b\x18\x8b\x15\xc2\x31\xe8\x2e\x4f"
                                  "\x83\x7c\x17\x08\x03\xe0\x14\x8d\x46\xa3\xd1\x5a\x0b\x69\x83\x40"
                                  "\xa7\xf0\xad\x27\x90\x17\x18\xa2\x9d\x0f\x06\x98\x8e\x5e\xd7\xf9"
                                  "\xf7\x9e\x88\x35\x02"_bytes;
constexpr auto alpha_second     = "\xff\x0a\x00\x00\x04\x80\x86\x40\x86\x56\x96\x76\x86\x46\x07\x50"
                                  "\x04\x21\x81\x88\xae\xac\x0d\x4e\x02\x08\x00\x01\x10\x00\x8c\x00"
                                  "\x4b\x18\x8b\x15\x0a\x9d\xbb\x5d\x82\x3b\xa9\x0b\x5c\x00\x18\x00"
                                  "\xd4\x5e\xbd\xde\x70\x5b\xcd\x19\xdb\x46\x8e\x2b\x9a\x15\x93\x71"
                                  "\xe9\x20\x01"_bytes;
constexpr auto special          = "\xff\x0a\x00\x70\xd0\x20\x80\x26\xcd\x6d\x0d\x40\x07\x80\x06\x00"
                                  "\x06\x00\x87\x03\xb2\xb9\x32\xb7\xb9\x37\x39\x89\x0e\x9a\x37\x38"
                                  "\x3a\x09\x08\x00\x01\x10\x00\x78\x00\x4b\x18\x8b\x15\x0a\x9d\x83"
                                  "\xf3\x72\xce\x3f\xa9\x0b\x5c\x00\x10\x00\xae\xb9\xde\x34\x87\x97"
                                  "\x6a\x94\xcf\xcc\x63\x6b\x00"_bytes;
constexpr auto subsampled_depth = "\xff\x0a\x10\x50\x30\x61\x14\x7a\x29\x6e\x04\x00\x4c\x80\x28\x00"
                                  "\x70\x01\xb5\x9f\x20\x00\x00\x15\x2a\xa3\x8c\x1b\xbc\x9c\xeb\xf9"
                                  "\xf2\x43\x87\xc5\xb4\x8d\xeb\x0c\x6d\xb5\x6d\x61\x09\x63\xb3\x3d"
                                  "\x17\x0a\x06\x09\x09\x67\xe0\xbc\x51\xd6\xf9\x4c\xd5\x49\x0e\xa6"
                                  "\x93\x34\x0f\x09\x0c\x84\x58\x54\x92\x48\x48\xe0\xc5\x6e\x7b\x33"
                                  "\x3e\x90\xd6\xd7\xe0\xfe\xdb\x64\x34\xf8\x47\x3c\x75\x72\x7a\xda"
                                  "\x5c\xdd\xbd\xa8\x83\xd7\x1b\xaa\x2b\x61\x93\x24\x91\x04"_bytes;
constexpr auto nearest_depth    = "\xff\x0a\x10\x50\x30\x81\x42\x2f\xc5\x0d\x03\x00\x00\x00\x00\x00"
                                  "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xc0\x03\x00"
                                  "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x4d\x80\x28\x00\x70\x01"
                                  "\xb5\x9f\x20\x00\x00\x15\x2a\xa3\x8c\x1b\xbc\x9c\xeb\xf9\xf2\x43"
                                  "\x87\xc5\xb4\x8d\xeb\x0c\x6d\xb5\x6d\x61\x09\x63\xb3\x3d\x17\x0a"
                                  "\x06\x09\x09\x67\xe0\xbc\x51\xd6\xf9\x4c\xd5\x49\x0e\xa6\x93\x34"
                                  "\x0f\x09\x0c\x84\x58\x54\x92\x48\x48\xe0\xc5\x6e\x7b\x33\x3e\x90"
                                  "\xd6\xd7\xe0\xfe\xdb\x64\x34\xf8\x47\x3c\x75\x72\x7a\xda\x5c\xdd"
                                  "\xbd\xa8\x83\xd7\x1b\xaa\x2b\x61\x93\x24\x91\x04"_bytes;
} // namespace

TEST(JxlChannels, DecodesMixedBitDepthsAndCountsAllOutputPlanes) {
    auto       decoder  = lijxl::Decoder::open(gray, { .max_output_bytes = 24_usize }).unwrap();
    const auto channels = decoder.extra_channels();
    ASSERT_EQ(channels.len(), 2_usize);
    EXPECT_TRUE(channels[0_usize].type == Channel::Depth);
    EXPECT_EQ(channels[0_usize].bits_per_sample, 16_u8);
    EXPECT_EQ(channels[0_usize].name.as_slice(), "z"_bytes);
    EXPECT_TRUE(channels[1_usize].type == Channel::SelectionMask);
    EXPECT_FALSE(decoder.info().alpha);

    auto image = rstd::move(decoder).decode().unwrap();
    ASSERT_EQ(image.extra_channels.len(), 2_usize);
    EXPECT_EQ(image.extra_channels[1_usize].name.as_slice(), "m"_bytes);
    EXPECT_TRUE(image.pixels.format() == licolor::PixelFormat::Gray8);
    EXPECT_EQ(image.pixels.bytes(), "\x0d\x2a\x47\x64\x81\x9e"_bytes);
    ASSERT_EQ(image.extra_planes.len(), 2_usize);
    const auto& depth = image.extra_planes[0_usize].pixels;
    EXPECT_TRUE(depth.format() == licolor::PixelFormat::Gray16);
    EXPECT_EQ(depth.bytes(), "\x11\x8a\x1d\x53\x29\x1c\x34\xe5\x40\xae\x4c\x77"_bytes);
    EXPECT_EQ(image.extra_planes[1_usize].pixels.bytes(), "\x42\x50\x5d\x6a\x78\x85"_bytes);
    EXPECT_TRUE(
        lijxl::decode(gray, { .max_output_bytes = 23_usize }).unwrap_err().is_LimitExceeded());
}

TEST(JxlChannels, InterleavesFirstAlphaAndPreservesOtherIndices) {
    auto decoder = lijxl::Decoder::open(alpha_second).unwrap();
    ASSERT_TRUE(decoder.info().alpha_channel.is_some());
    EXPECT_EQ(*decoder.info().alpha_channel, 1_usize);
    ASSERT_EQ(decoder.extra_channels().len(), 3_usize);
    EXPECT_TRUE(decoder.extra_channels()[2_usize].type == Channel::Thermal);
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_TRUE(frame.pixels.format() == licolor::PixelFormat::Rgba8);
    EXPECT_EQ(frame.pixels.bytes(), "\x0d\x2a\x47\x42\x64\x81\x9e\x50\xbb\xd8\xf5\x5d"_bytes);
    ASSERT_EQ(frame.extra_planes.len(), 2_usize);
    EXPECT_EQ(frame.extra_planes[0_usize].channel_index, 0_usize);
    EXPECT_EQ(frame.extra_planes[0_usize].pixels.bytes(), "\x11\x1d\x29"_bytes);
    EXPECT_EQ(frame.extra_planes[1_usize].channel_index, 2_usize);
    EXPECT_EQ(frame.extra_planes[1_usize].pixels.bytes(), "\x73\x82\x91"_bytes);
}

TEST(JxlChannels, OmitsSeparatePlanesWithoutLosingAlphaOrDescriptions) {
    auto decoder =
        lijxl::Decoder::open(
            alpha_second, { .max_output_bytes = 12_usize }, {}, { .extra_planes = false })
            .unwrap();
    EXPECT_EQ(decoder.extra_channels().len(), 3_usize);
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_TRUE(frame.extra_planes.is_empty());
    EXPECT_EQ(frame.pixels.bytes(), "\x0d\x2a\x47\x42\x64\x81\x9e\x50\xbb\xd8\xf5\x5d"_bytes);
    decoder.rewind().unwrap();
    EXPECT_TRUE(decoder.next_frame_f32().unwrap_err().is_LimitExceeded());
}

TEST(JxlChannels, FloatOutputPreservesChannelOrderAndCountsEverySample) {
    auto short_buffer =
        lijxl::Decoder::open(alpha_second, { .max_output_bytes = 71_usize }).unwrap();
    EXPECT_TRUE(short_buffer.next_frame_f32().unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(short_buffer.next_frame().unwrap_err().is_InvalidState());

    auto decoder = lijxl::Decoder::open(alpha_second, { .max_output_bytes = 72_usize }).unwrap();
    auto frame   = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.channels, 6_usize);
    ASSERT_EQ(frame.samples.len(), 18_usize);
    constexpr auto first = "\x0d\x2a\x47\x11\x42\x73"_bytes;
    for (usize i {}; i < first.len(); ++i)
        EXPECT_TRUE((frame.samples[i] - first[i].as_cast<f32>() / f32(255.f)).abs() < f32(1e-6f));
}

TEST(JxlChannels, KeepsSpotColorCfaAndOptionalPlanesSeparate) {
    auto image = lijxl::decode(special).unwrap();
    ASSERT_EQ(image.extra_channels.len(), 3_usize);
    const auto& spot = image.extra_channels[0_usize];
    EXPECT_TRUE(spot.type == Channel::SpotColor);
    EXPECT_EQ(spot.spot_color[0_usize], f32(.75f));
    EXPECT_EQ(spot.spot_color[3_usize], f32(.5f));
    EXPECT_TRUE(image.extra_channels[1_usize].type == Channel::Cfa);
    EXPECT_EQ(image.extra_channels[1_usize].cfa_channel, 7_u32);
    EXPECT_TRUE(image.extra_channels[2_usize].type == Channel::Optional);
    EXPECT_EQ(image.pixels.bytes(), "\x0d\x2a\x47\x64\x81\x9e"_bytes);
    ASSERT_EQ(image.extra_planes.len(), 3_usize);
    EXPECT_EQ(image.extra_planes[0_usize].pixels.bytes(), "\x11\x1d"_bytes);
    EXPECT_EQ(image.extra_planes[1_usize].pixels.bytes(), "\x42\x50"_bytes);
    EXPECT_EQ(image.extra_planes[2_usize].pixels.bytes(), "\x73\x82"_bytes);
}

TEST(JxlChannels, UpsamplesDepthAtOddVarDctEdges) {
    auto image = lijxl::decode(subsampled_depth).unwrap();
    ASSERT_EQ(image.extra_channels.len(), 1_usize);
    EXPECT_EQ(image.extra_channels[0_usize].dim_shift, 1_u8);
    ASSERT_EQ(image.extra_planes.len(), 1_usize);
    const auto& depth = image.extra_planes[0_usize].pixels;
    EXPECT_EQ(depth.width(), 5_u32);
    EXPECT_EQ(depth.height(), 3_u32);
    EXPECT_EQ(depth.bytes(), "\x35\x35\x35\x40\x4a\x41\x49\x56\x64\x6f\x76\x7e\x8b\x99\xa4"_bytes);
}

TEST(JxlChannels, ChargesEveryPixelPlaneToTheOutputAllocator) {
    auto decoder = lijxl::Decoder::open(gray).unwrap();
    auto budget =
        rstd::alloc::BudgetAllocator<>::try_make(usize(2 * sizeof(lijxl::ExtraPlane) + 23))
            .unwrap();
    auto frame = decoder.next_frame(rstd::alloc::SharedAllocator::make(budget.clone()));
    EXPECT_TRUE(frame.unwrap_err().is_Allocation());
    EXPECT_EQ(budget.statistics().live_bytes, 0_usize);

    auto floats = lijxl::Decoder::open(alpha_second).unwrap();
    auto tiny   = rstd::alloc::BudgetAllocator<>::try_make(71_usize).unwrap();
    auto output = floats.next_frame_f32(rstd::alloc::SharedAllocator::make(tiny.clone()));
    EXPECT_TRUE(output.unwrap_err().is_Allocation());
    EXPECT_EQ(tiny.statistics().live_bytes, 0_usize);
}

TEST(JxlChannels, AppliesCustomUpsamplingWeights) {
    auto image = lijxl::decode(nearest_depth).unwrap();
    ASSERT_EQ(image.extra_planes.len(), 1_usize);
    const auto& depth = image.extra_planes[0_usize].pixels;
    EXPECT_EQ(depth.bytes(), "\x35\x35\x4c\x4c\x5e\x35\x35\x4c\x4c\x5e\x8d\x8d\xa4\xa4\xb6"_bytes);
}
