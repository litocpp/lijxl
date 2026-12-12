#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
// libjxl 0.11 streams with a gamma-2 gray profile and an RGB profile with distinct channel curves.
constexpr auto gray     = "\xff\x0a\x00\x00\x04\x80\x30\x1a\x29\xe1\x00\xd9\x90\x8d\x67\x4a"
                          "\x81\x99\xbd\x57\x94\x93\x3a\xc6\x46\x7f\x65\x00\xc7\xde\x78\xed"
                          "\xcd\xf5\x2f\x00\x5a\x9f\xf5\xbf\x19\xbe\x0b\x15\x01\xe0\x02\x00"
                          "\x00\x00\x02\x00\x00\x00\x00\x00\x00\x00\xd4\x5e\xab\x40\xa7\xdb"
                          "\x90\x07\x08\x04\x01\x00\x2c\x00\x4b\x18\x8b\x15\xc2\x49\x02\xe6"
                          "\x18\x20\x3f"_bytes;
constexpr auto gray_icc = "\x00\x00\x00\xc0\x6c\x63\x6d\x73\x02\x20\x00\x00\x6d\x6e\x74\x72"
                          "\x47\x52\x41\x59\x58\x59\x5a\x20\x07\xd0\x00\x01\x00\x01\x00\x00"
                          "\x00\x00\x00\x00\x61\x63\x73\x70\x41\x50\x50\x4c\x00\x00\x00\x00"
                          "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                          "\x00\x00\x00\x01\x00\x00\xf6\xd6\x00\x01\x00\x00\x00\x00\xd3\x2d"
                          "\x6c\x63\x6d\x73\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                          "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                          "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                          "\x00\x00\x00\x02\x77\x74\x70\x74\x00\x00\x00\x9c\x00\x00\x00\x14"
                          "\x6b\x54\x52\x43\x00\x00\x00\xb0\x00\x00\x00\x0e\x58\x59\x5a\x20"
                          "\x00\x00\x00\x00\x00\x00\xf6\xd6\x00\x01\x00\x00\x00\x00\xd3\x2d"
                          "\x63\x75\x72\x76\x00\x00\x00\x00\x00\x00\x00\x01\x02\x00\x00\x00"_bytes;
constexpr auto xyb      = "\xff\x0a\x00\x10\x90\x42\x95\x25\x1c\x20\x1e\x1b\x91\x07\xd9\x16"
                          "\x07\x57\x04\x5b\x3d\xcb\xa0\xda\xc2\xf0\x9a\xa0\x9a\xd1\x68\x34"
                          "\x5a\xaa\xc1\x52\x0d\xe0\xd8\x1b\xaf\xbd\xd9\x87\x00\xc0\x3b\x50"
                          "\xa5\x00\xb8\x00\x00\x00\x80\x02\x00\x00\x00\x00\x00\x00\x00\x62"
                          "\x8f\x55\x41\xa6\xbf\x71\x6f\x40\x7c\x9c\x3a\x3d\x10\x4e\xcc\x85"
                          "\xdc\x72\x60\x31\x59\x3e\xc9\x87\x79\x08\xc4\x96\x21\x68\x80\x16"
                          "\x00\x00\x13\x88\x02\x00\xc4\x00\xb5\x9f\x20\x00\x00\x15\x2a\xa3"
                          "\x8c\x1b\xbc\x9c\xeb\xf9\xf2\x43\x87\xc5\xb4\x8d\xeb\x0c\x6d\xb5"
                          "\x6d\x61\x09\x63\xb3\xbd\x30\x48\x48\x38\x83\x8d\x8b\xec\xb9\x39"
                          "\x56\xe3\xf7\x18\x90\x10\x95\x24\x00"_bytes;
// A 4:4:4 JPEG transcoded with the same RGB profile.
constexpr auto transcoded = "\xff\x0a\x00\x70\x10\x42\x95\x25\x1c\x20\x1e\x1b\x91\x07\xd9\x16"
                            "\x07\x57\x04\x5b\x3d\xcb\xa0\xda\xc2\xf0\x9a\xa0\x9a\xd1\x68\x34"
                            "\x5a\xaa\xc1\x52\x0d\xe0\xd8\x1b\xaf\xbd\xd9\x87\x00\xc0\x3b\x50"
                            "\xa5\x00\xb8\x00\x00\x00\x80\x02\x00\x00\x00\x00\x00\x00\x00\x62"
                            "\x8f\x55\x41\xa6\xbf\x71\x6f\x40\x7c\x9c\x3a\x3d\x10\x4e\xcc\x85"
                            "\xdc\x72\x60\x31\x59\x3e\xc9\x87\x79\x08\xc4\x96\x21\x68\x80\x16"
                            "\x00\xe0\x5b\x00\x10\x00\xd4\x02\x08\x71\x08\x70\x08\x71\xfe\xff"
                            "\x0e\x00\x00\x18\x00\x08\x00\x01\x00\x00\x00\x00\x00\x80\x80\x25"
                            "\x89\xa4\x88\xbb\xb9\x1e\x02\x00\x94\xc9\x5a\xdc\x0b\x50\x28\xcc"
                            "\x48\x41\x61\x32\xee\xa2\x22\x19\xc9\xc8\x18\x63\x8c\x12\x43\xc0"
                            "\x71\x00\x30\xb1\x45\x71\x80\x02\x2d\x1c\x9c\x00\x62\xca\x94\x8e"
                            "\xe8\x8c\x97\x82\xd2\xc4\x22\xd2\x89\xe4\x27\x6c\x77\x11\x39\xa4"
                            "\x4f\x06\xb1\xa0\x5e\xc5\x92\x89\x45\x1e\xa9\x6a\xd5\x30\xd0\xd0"
                            "\x55\xcf\x29\x68\xe6\x1c\xfc\x44\x12\x95\x31\x53\x44\x85\x1f\xed"
                            "\x8d\x6a\xf5\x9f\xb0\x60\xbf\xb4\xb6\x5a\x5b\x53\x36\x79\xe8\x5b"
                            "\x63\x1f\xa0\x8e\xdf\xc2\x64\x63\x11\x00\x00\x00\x00\x00\x40\x49"
                            "\x22\x19\x82\xbb\x1d\x39\x55\xf5\x90\x74\xbe\x83\x6a\x03\xe8\x01"
                            "\x00\x22\x88\xf4\xfd\x0c\xca\x05\x60\x0e\x00\xd0\x00"_bytes;
} // namespace

TEST(JxlIcc, PreservesOriginalSamplesAndTransfersProfileToImage) {
    auto decoder = lijxl::Decoder::open(gray, { .max_icc_bytes = gray_icc.len() }).unwrap();
    EXPECT_TRUE(decoder.info().transfer_function == lijxl::TransferFunction::Icc);
    EXPECT_TRUE(decoder.info().transfer_curve().is_none());
    auto profile = decoder.original_icc().unwrap();
    EXPECT_EQ(profile.bytes(), gray_icc);
    EXPECT_EQ(profile.header().color_space, licolor::icc::gray_space);
    auto encoding = decoder.color_encoding().unwrap();
    EXPECT_TRUE(encoding.is_gray());
    auto image = rstd::move(decoder).decode().unwrap();
    EXPECT_TRUE(decoder.original_icc().is_none());
    EXPECT_TRUE(decoder.color_encoding().unwrap_err().is_InvalidState());
    EXPECT_EQ(image.pixels.bytes(), "\x00\x80\xff"_bytes);
    auto       moved    = rstd::move(image);
    const auto retained = moved.original_icc().unwrap();
    EXPECT_TRUE(retained.bytes().as_raw_ptr() == profile.bytes().as_raw_ptr());
    EXPECT_EQ(retained.bytes(), gray_icc);
    auto transform = licolor::ColorTransform::make(
                         moved.color_encoding().unwrap(),
                         licolor::ColorEncoding::gray(licolor::TransferCurve::linear()))
                         .unwrap();
    auto result =
        licolor::PixelBuffer::make(3_u32, 1_u32, licolor::PixelFormat::Gray8, 3_usize).unwrap();
    ASSERT_TRUE(
        licolor::transform_pixels(transform, moved.pixels.view(), result.view_mut()).is_ok());
    EXPECT_EQ(result.bytes(), "\x00\x40\xff"_bytes);
}

TEST(JxlIcc, XybReturnsLinearSamplesWithSeparateOriginalProfile) {
    auto image = lijxl::decode(xyb).unwrap();
    EXPECT_TRUE(image.header.transfer_function == lijxl::TransferFunction::Linear);
    EXPECT_FALSE(image.header.uses_original_color);
    EXPECT_TRUE(image.header.original_color.transfer_function == lijxl::TransferFunction::Icc);
    EXPECT_TRUE(image.header.pixel_color().transfer_function == lijxl::TransferFunction::Linear);
    EXPECT_EQ(image.pixels.bytes(), "\x9c\x2d\x10"_bytes);
    const auto profile = image.original_icc().unwrap();
    EXPECT_EQ(profile.bytes().len(), 328_usize);
    EXPECT_EQ(profile.header().color_space, licolor::icc::rgb_space);
    auto original = licolor::ColorEncoding::from_icc(profile).unwrap();
    auto transform =
        licolor::ColorTransform::make(rstd::move(original), image.color_encoding().unwrap())
            .unwrap();
    const auto linear = transform.apply({ .5_f64, .5_f64, .5_f64 });
    EXPECT_TRUE((linear[0_usize] - .25_f64).abs() < .0002_f64);
    EXPECT_TRUE((linear[1_usize] - .176777_f64).abs() < .0002_f64);
    EXPECT_TRUE((linear[2_usize] - .25_f64).abs() < .0002_f64);
}

TEST(JxlIcc, RestoresYcbcrBeforeApplyingOriginalRgbEncoding) {
    auto image = lijxl::decode(transcoded).unwrap();
    EXPECT_TRUE(image.header.transfer_function == lijxl::TransferFunction::Icc);
    EXPECT_EQ(image.pixels.bytes(), "\xc5\x29\x3b\x00\xe6\x7d"_bytes);
    auto other = lijxl::Decoder::open(xyb).unwrap();
    EXPECT_EQ(image.original_icc()->bytes(), other.original_icc()->bytes());
    auto transform = licolor::ColorTransform::make(image.color_encoding().unwrap(),
                                                   licolor::ColorEncoding::linear_srgb())
                         .unwrap();
    auto result =
        licolor::PixelBuffer::make(2_u32, 1_u32, licolor::PixelFormat::Rgb8, 6_usize).unwrap();
    ASSERT_TRUE(
        licolor::transform_pixels(transform, image.pixels.view(), result.view_mut()).is_ok());
    EXPECT_EQ(result.bytes(), "\x98\x03\x0e\x00\xc5\x3d"_bytes);
}

TEST(JxlIcc, DestinationOwnsItsProfileSeparatelyFromTheEmbeddedOne) {
    auto       decoder = lijxl::Decoder::open(transcoded).unwrap();
    auto       target  = licolor::icc::ProfileView::parse(gray_icc).unwrap().to_owned().unwrap();
    const auto address = target.bytes().as_raw_ptr();
    ASSERT_TRUE(decoder.set_output_color(rstd::move(target)).is_ok());
    EXPECT_TRUE(decoder.info().grayscale);
    EXPECT_TRUE(decoder.color_encoding().unwrap().is_gray());
    EXPECT_EQ(decoder.pixel_icc()->bytes(), gray_icc);
    EXPECT_EQ(decoder.original_icc()->header().color_space, licolor::icc::rgb_space);
    auto image = rstd::move(decoder).decode().unwrap();
    EXPECT_TRUE(decoder.pixel_icc().is_none());
    EXPECT_TRUE(image.pixel_icc()->bytes().as_raw_ptr() == address);
    EXPECT_EQ(image.original_icc()->header().color_space, licolor::icc::rgb_space);
    EXPECT_TRUE(image.color_encoding().unwrap().is_gray());
    EXPECT_TRUE(image.pixels.format() == licolor::PixelFormat::Gray8);
    EXPECT_EQ(image.pixels.bytes().len(), 2_usize);
}

TEST(JxlIcc, OutputExpansionHonorsLimitsAndCanBeRetried) {
    auto decoder = lijxl::Decoder::open(gray, { .max_output_bytes = 8_usize }).unwrap();
    EXPECT_TRUE(
        decoder.set_output_color(lijxl::ColorDescription {}).unwrap_err().is_LimitExceeded());
    EXPECT_EQ(decoder.pixel_icc()->bytes(), gray_icc);
    ASSERT_TRUE(
        decoder.set_output_color({ .transfer_function = lijxl::TransferFunction::Linear }, true)
            .is_ok());
    EXPECT_TRUE(decoder.pixel_icc().is_none());
    EXPECT_EQ(decoder.original_icc()->bytes(), gray_icc);
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes(), "\x00\x40\xff"_bytes);
}

TEST(JxlIcc, RejectsMismatchedProfileChannels) {
    Vec<u8> rgb;
    rgb.extend_from_slice(gray);
    rgb[6_usize] = 0x10_u8;
    EXPECT_TRUE(lijxl::Decoder::open(rgb.as_slice()).unwrap_err().is_InvalidData());
}

TEST(JxlIcc, LimitsAndTruncation) {
    EXPECT_TRUE(lijxl::Decoder::open(gray, { .max_icc_bytes = gray_icc.len() - 1_usize })
                    .unwrap_err()
                    .is_LimitExceeded());
    EXPECT_TRUE(lijxl::Decoder::open(xyb, { .max_working_bytes = 64_usize })
                    .unwrap_err()
                    .is_LimitExceeded());
    for (usize i {}; i < gray.len(); ++i)
        EXPECT_TRUE(lijxl::decode(gray.subslice(0_usize, i)).is_err());
}

TEST(JxlIcc, EncodesGrayProfileWithoutChangingItsBytes) {
    auto source  = lijxl::Decoder::open(gray).unwrap();
    auto encoder = lijxl::Encoder::create({ .width  = 2_u32,
                                            .height = 1_u32,
                                            .format = licolor::PixelFormat::Gray8,
                                            .icc    = source.original_icc() })
                       .unwrap();
    auto wrong =
        lijxl::Encoder::create({ .width = 2_u32, .height = 1_u32, .icc = source.original_icc() });
    EXPECT_TRUE(wrong.unwrap_err().is_InvalidData());
    encoder.add_frame({ 2_u32, 1_u32, licolor::PixelFormat::Gray8, 2_usize, "az"_bytes }).unwrap();
    auto bytes = encoder.finish().unwrap();
    auto dec   = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    EXPECT_EQ(dec.original_icc()->bytes(), gray_icc);
    auto frame = dec.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes(), "az"_bytes);
}
