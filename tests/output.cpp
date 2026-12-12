#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
using Format = licolor::PixelFormat;
using Tf     = lijxl::TransferFunction;

// Four pixels encoded with libjxl 0.11.2. The CMYK profile uses a v2 Lab LUT.
constexpr auto cmyk    = "\x00\x00\x00\x0c\x4a\x58\x4c\x20\x0d\x0a\x87\x0a\x00\x00\x00\x14"
                         "\x66\x74\x79\x70\x6a\x78\x6c\x20\x00\x00\x00\x00\x6a\x78\x6c\x20"
                         "\x00\x00\x00\x09\x6a\x78\x6c\x6c\x0a\x00\x00\x00\xfc\x6a\x78\x6c"
                         "\x63\xff\x0a\x00\x00\x06\x80\x42\x0a\x80\x70\xf3\x30\x20\x61\x1a"
                         "\x00\x95\x29\x8a\x38\x8d\x7d\xbf\x27\x94\x6e\xe1\xd7\xbe\x70\x11"
                         "\xd4\x4a\x20\xb0\x95\x40\x20\x8b\xd6\x0a\xb0\x00\x98\xf5\xe8\xd6"
                         "\x73\xfc\x0f\x40\x15\x90\xb8\x7c\x6e\x56\xe8\x8d\x06\x3a\x6a\x9a"
                         "\x34\xe9\x33\x96\x31\x00\x0e\xf8\x19\x8b\x3f\xc6\xc1\x48\x0b\x03"
                         "\x2d\x8c\x74\x30\x10\x62\x8f\x95\x05\x90\xe9\x34\xb7\x36\x4d\x8f"
                         "\x04\x10\xb5\xc0\xfa\xea\xf6\x07\xfd\x42\x81\xfc\xf3\xe7\x5e\xb7"
                         "\x08\x80\x00\x70\x66\xe0\xa8\xc8\xb7\x4a\x06\x33\x01\x1c\x15\xe6"
                         "\xae\x01\x30\xc6\xc0\x51\xf9\x6d\x95\x0c\x4f\x06\x70\x54\xca\x01"
                         "\xf8\xc4\x27\xf3\x03\x3c\x2a\xd8\xad\x02\x60\x26\x47\x45\xb6\xa7"
                         "\xfa\xa4\x19\xe0\x51\x29\x6d\x15\x00\xf0\x56\x77\xaf\xb7\xbc\xaa"
                         "\xf8\xd7\xbc\xe0\xa6\x0d\xb0\xf5\x56\xbb\xff\xd2\xaf\xfe\x07\x0c"
                         "\x70\x57\xef\xe7\x2f\xb3\x3f\x54\x08\x40\x00\x01\x00\x98\x00\x4b"
                         "\x12\xc5\x82\x85\x24\x16\x01\xdd\x1d\x01\x00\xc2\x89\xf6\xe8\x02"
                         "\x13\x00\x06\x80\xc8\x89\x1f\xe6\x86\x68\x27\x46\x2d\xca\xb0\x19"
                         "\xaa\x3a\xfd\x76\x0b"_bytes;
constexpr auto spot    = "\xff\x0a\x00\x00\x06\x80\x46\x02\x00\x80\x07\x00\x00\x80\x06\x00"
                         "\x87\x00\x00\x00\x00\xe0\x01\xc0\x01\xd0\x91\x08\x00\x01\x10\x00"
                         "\xc0\x00\x4b\x12\xc5\x82\x85\x24\x16\xd1\x9d\x0b\x05\x00\xa0\x7c"
                         "\xea\x5a\x17\xb8\x00\x40\x00\xc8\xef\xf5\x9f\x83\xa1\x72\x24\x08"
                         "\x36\x69\x0b\x0d\x04\x7c\xe5\xc7\x4a\x9a\xb2\x17\x34\xc9\x7f\x1d"
                         "\x1e\x06"_bytes;
constexpr auto premult = "\xff\x0a\x00\x00\x06\x80\x06\x00\x09\x00\x00\x1e\x00\x00\x00\x1a"
                         "\x00\x1c\x02\x00\x00\x00\x80\x07\x00\x07\x40\x47\x02\x08\x00\x01"
                         "\x10\x00\xb8\x00\x4b\x12\xc5\x82\x85\x24\x16\x51\x6f\x3b\x7e\x1c"
                         "\x90\x57\x2b\x09\xad\x0b\x5c\x00\x20\x00\x40\xe6\x7e\x45\xad\xd0"
                         "\x40\x8e\x10\xb7\x61\xc9\x0c\x04\x75\xde\xf3\x1a\xa8\x91\x7f\x4e"
                         "\x78\x18"_bytes;
} // namespace

TEST(JxlOutput, InterleavesBlackAtItsDeclaredIndexAndLeavesAlphaSeparate) {
    EXPECT_TRUE(lijxl::Decoder::open(cmyk, { .max_output_bytes = 19_usize })
                    .unwrap_err()
                    .is_LimitExceeded());
    auto decoder = lijxl::Decoder::open(cmyk, { .max_output_bytes = 20_usize }).unwrap();
    ASSERT_TRUE(decoder.info().is_cmyk());
    EXPECT_EQ(*decoder.info().black_channel, 1_usize);
    EXPECT_EQ(*decoder.info().alpha_channel, 0_usize);
    EXPECT_TRUE(decoder.color_encoding().unwrap().is_cmyk());
    auto image = rstd::move(decoder).decode().unwrap();
    EXPECT_TRUE(image.pixels.format() == Format::Cmyk8);
    EXPECT_EQ(image.pixels.bytes(),
              "\x00\x00\x00\x00\x00\x00\x00\xff\xff\x00\x00\x00\x66\x99\xcc\x99"_bytes);
    EXPECT_EQ(image.original_icc()->bytes(), image.pixel_icc()->bytes());
    ASSERT_EQ(image.extra_planes.len(), 1_usize);
    EXPECT_EQ(image.extra_planes[0_usize].channel_index, 0_usize);
    EXPECT_EQ(image.extra_planes[0_usize].pixels.bytes(), "\xff\x00\x80\x40"_bytes);
    auto header          = image.header;
    header.black_is_wide = true;
    EXPECT_TRUE(header.pixel_format() == Format::Cmyk16);
}

TEST(JxlOutput, RequiresBlackForCmykAndPreservesRawOutputAfterUnsupportedRequests) {
    Vec<u8> invalid;
    invalid.extend_from_slice(cmyk);
    invalid[56_usize] = 6_u8; // SelectionMask instead of Black.
    EXPECT_TRUE(lijxl::Decoder::open(invalid.as_slice()).unwrap_err().is_InvalidData());
    EXPECT_TRUE(
        lijxl::Decoder::open(cmyk, { .max_icc_bytes = 507_usize }).unwrap_err().is_LimitExceeded());
    auto decoder = lijxl::Decoder::open(cmyk).unwrap();
    auto profile = decoder.original_icc()->to_owned().unwrap();
    EXPECT_TRUE(decoder.set_output_color(rstd::move(profile)).unwrap_err().is_Unsupported());
    EXPECT_TRUE(decoder.info().is_cmyk());
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_TRUE(frame.pixels.format() == Format::Cmyk8);
}

TEST(JxlOutput, CmykPixelsCanBeTransformedDirectlyByLicolor) {
    auto image     = lijxl::decode(cmyk).unwrap();
    auto transform = licolor::ColorTransform::make(image.color_encoding().unwrap(),
                                                   licolor::ColorEncoding::srgb())
                         .unwrap();
    auto rgb       = licolor::PixelBuffer::make(4_u32, 1_u32, Format::Rgb8, 12_usize).unwrap();
    ASSERT_TRUE(licolor::transform_pixels(transform, image.pixels.view(), rgb.view_mut()).is_ok());
    auto decoder = lijxl::Decoder::open(cmyk).unwrap();
    ASSERT_TRUE(decoder.set_output_color({ .primaries = licolor::RgbPrimaries::srgb() }).is_ok());
    auto frame = decoder.next_frame().unwrap().unwrap();
    for (usize i {}; i < 4_usize; ++i)
        EXPECT_EQ(rgb.bytes().subslice(i * 3_usize, 3_usize),
                  frame.pixels.bytes().subslice(i * 4_usize, 3_usize));
}

TEST(JxlOutput, ConvertsInkWithTheSourceProfileAndRetainsBlack) {
    auto decoder = lijxl::Decoder::open(cmyk).unwrap();
    ASSERT_TRUE(decoder.set_output_color(lijxl::ColorDescription {}).is_ok());
    EXPECT_FALSE(decoder.info().is_cmyk());
    EXPECT_TRUE(decoder.pixel_icc().is_none());
    EXPECT_EQ(decoder.original_icc()->bytes().len(), 508_usize);
    EXPECT_EQ(decoder.color_encoding().unwrap().channels(), 3_usize);
    auto image = rstd::move(decoder).decode().unwrap();
    EXPECT_TRUE(image.pixels.format() == Format::Rgba8);
    EXPECT_TRUE(image.pixel_icc().is_none());
    EXPECT_TRUE(image.original_icc().is_some());
    EXPECT_TRUE(image.header.original_color.transfer_function == Tf::Icc);
    EXPECT_TRUE(image.header.pixel_color().transfer_function == Tf::Srgb);
    ASSERT_EQ(image.extra_planes.len(), 1_usize);
    EXPECT_EQ(image.extra_planes[0_usize].channel_index, 1_usize);
    EXPECT_EQ(image.extra_planes[0_usize].pixels.bytes(), "\xff\x00\xff\x66"_bytes);
    EXPECT_EQ(image.pixels.bytes()[7_usize], 0_u8);
    EXPECT_EQ(image.pixels.bytes()[11_usize], 128_u8);
    EXPECT_EQ(image.pixels.bytes()[15_usize], 64_u8);
    EXPECT_TRUE(decoder.set_render_spot_colors(true).unwrap_err().is_InvalidState());
}

TEST(JxlOutput, PreservesRawFloatOrderAndUnclippedSrgb) {
    auto source = lijxl::Decoder::open(cmyk).unwrap();
    auto raw    = source.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(raw.channels, 5_usize);
    EXPECT_EQ(raw.samples[5_usize], f32(1));
    EXPECT_EQ(raw.samples[8_usize], f32(0));
    EXPECT_EQ(raw.samples[9_usize], f32(0));
    EXPECT_EQ(raw.samples[14_usize], f32(1));
    auto decoder = lijxl::Decoder::open(cmyk).unwrap();
    ASSERT_TRUE(decoder.set_output_color(lijxl::ColorDescription {}).is_ok());
    auto converted = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(converted.channels, 5_usize);
    // Independent Little CMS relative colorimetric output, including out-of-gamut blue.
    constexpr array<float, 12> rgb { 1.f,      1.f,      1.f,       .322696f, .322696f, .322696f,
                                     .546834f, .947526f, 1.071265f, .429128f, .366790f, .315766f };
    for (usize p {}; p < 4_usize; ++p) {
        for (usize c {}; c < 3_usize; ++c)
            EXPECT_TRUE((converted.samples[p * 5_usize + c] - f32(rgb[p * 3_usize + c])).abs() <
                        f32(.001f));
        for (usize c = 3_usize; c < 5_usize; ++c)
            EXPECT_EQ(converted.samples[p * 5_usize + c], raw.samples[p * 5_usize + c]);
    }
}

TEST(JxlOutput, RendersSpotsInOrderBeforeConversionAndKeepsAllPlanes) {
    auto decoder = lijxl::Decoder::open(spot).unwrap();
    ASSERT_TRUE(decoder.set_render_spot_colors(true).is_ok());
    auto image = rstd::move(decoder).decode().unwrap();
    EXPECT_EQ(image.pixels.bytes().subslice(4_usize, 4_usize), "\x40\xdf\x87\x00"_bytes);
    ASSERT_EQ(image.extra_planes.len(), 2_usize);
    EXPECT_EQ(image.extra_planes[0_usize].pixels.bytes(), "\x00\xff\x80\xff"_bytes);
    EXPECT_EQ(image.extra_planes[1_usize].pixels.bytes(), "\x00\xff\xff\x00"_bytes);
    auto linear = lijxl::Decoder::open(spot).unwrap();
    ASSERT_TRUE(linear.set_output_color({ .transfer_function = Tf::Linear }).is_ok());
    ASSERT_TRUE(linear.set_render_spot_colors(true).is_ok());
    auto frame = linear.next_frame_f16().unwrap().unwrap();
    ASSERT_EQ(frame.channels, 6_usize);
    EXPECT_EQ(frame.samples[6_usize], licolor::encode_f16(f32(.05087609f)));
    EXPECT_EQ(frame.samples[9_usize], 0_u16);
    EXPECT_EQ(frame.samples[10_usize], 0x3c00_u16);
    EXPECT_EQ(frame.samples[11_usize], 0x3c00_u16);
    EXPECT_TRUE(linear.set_render_spot_colors(false).unwrap_err().is_InvalidState());
    EXPECT_TRUE(linear.set_output_color(lijxl::ColorDescription {}).unwrap_err().is_InvalidState());
}

TEST(JxlOutput, RendersSpotsOnAssociatedValuesAndTransformsStraightColors) {
    auto decoder = lijxl::Decoder::open(premult).unwrap();
    ASSERT_TRUE(decoder.extra_channels()[0_usize].alpha_premultiplied);
    ASSERT_TRUE(decoder.set_render_spot_colors(true).is_ok());
    auto frame = decoder.next_frame_f32().unwrap().unwrap();
    EXPECT_EQ(frame.samples[6_usize], f32(.125f));
    EXPECT_EQ(frame.samples[7_usize], f32(.75f));
    EXPECT_EQ(frame.samples[8_usize], f32(.40625f));
    EXPECT_EQ(frame.samples[9_usize], f32());
    auto linear = lijxl::Decoder::open(premult).unwrap();
    ASSERT_TRUE(linear.set_output_color({ .transfer_function = Tf::Linear }).is_ok());
    auto pixels = linear.next_frame_f32().unwrap().unwrap();
    EXPECT_EQ(pixels.samples[6_usize], f32());
    EXPECT_TRUE((pixels.samples[13_usize] - f32(128.f / 255.f)).abs() < f32(1.e-6f));
    EXPECT_TRUE((pixels.samples[18_usize] - f32(.0781f)).abs() < f32(.001f));
}

TEST(JxlOutput, ChecksLimitsOnSelectedFormatAndLeavesFailedRequestsRetryable) {
    auto decoder = lijxl::Decoder::open(spot, { .max_output_bytes = 32_usize }).unwrap();
    EXPECT_TRUE(
        decoder.set_output_color({ .transfer_function = Tf::Icc }).unwrap_err().is_InvalidData());
    ASSERT_TRUE(decoder.set_output_color({ .transfer_function = Tf::Linear }, true).is_ok());
    EXPECT_TRUE(
        decoder.set_output_color({ .transfer_function = Tf::Gamma }).unwrap_err().is_InvalidData());
    EXPECT_TRUE(decoder.info().pixel_format() == Format::GrayAlpha8);
    EXPECT_TRUE(decoder.info().pixel_color().transfer_function == Tf::Linear);
    auto frame = decoder.next_frame_f16().unwrap().unwrap();
    EXPECT_EQ(frame.channels, 4_usize);
    EXPECT_EQ(frame.samples.len(), 16_usize);
}

TEST(JxlOutput, WritesInkCoverageWithImplicitBlackAndCmykProfile) {
    auto source  = lijxl::decode(cmyk).unwrap();
    auto encoder = lijxl::Encoder::create({ .width  = source.header.width,
                                            .height = source.header.height,
                                            .format = Format::Cmyk8,
                                            .icc    = source.original_icc() })
                       .unwrap();
    encoder.add_frame(source.pixels.view()).unwrap();
    auto encoded   = encoder.finish().unwrap();
    auto roundtrip = lijxl::decode(encoded.as_slice()).unwrap();
    EXPECT_TRUE(roundtrip.header.is_cmyk());
    EXPECT_EQ(roundtrip.original_icc()->bytes(), source.original_icc()->bytes());
    EXPECT_EQ(roundtrip.pixels.bytes(), source.pixels.bytes());
}
