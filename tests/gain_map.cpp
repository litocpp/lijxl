#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
using lijxl::GainMap;
using lijxl::GainMapColor;
using Tf = lijxl::TransferFunction;

// libjxl 0.13.0 JxlGainMapWriteBundle with a three-pixel grayscale codestream.
constexpr auto bundle = "\x00\x00\x3d\x00\x00\x00\x00\x40\x00\x00\x00\x00\x00\x00\x00\x01"
                        "\x00\x00\x00\x03\x00\x00\x00\x01\xff\xff\xff\xff\x00\x00\x00\x02"
                        "\x00\x00\x00\x03\x00\x00\x00\x01\x00\x00\x00\x01\x00\x00\x00\x01"
                        "\x00\x00\x00\x01\x00\x00\x00\x40\x00\x00\x00\x01\x00\x00\x00\x40"
                        "\x02\x14\x2d\x00\x00\x00\x3b\x46\x4a\x38\x40\x36\x64\xe3\x99\x52"
                        "\x60\x66\xef\x15\xe5\xa4\x8e\xb1\xd1\x5f\x19\xc0\xb1\x37\x5e\x7b"
                        "\x73\xfd\x0b\x80\xd6\x67\xfd\x6f\x86\xef\x42\x45\x00\xb8\x00\x00"
                        "\x00\x80\x00\x00\x00\x00\x00\x00\x00\x00\xb5\xd7\x2a\xd0\xe9\x36"
                        "\xe4\x01\xff\x0a\x00\x00\x04\x80\xa0\xb8\x11\x08\x00\x01\x00\x34"
                        "\x00\x4b\x12\xc5\x82\x85\x24\x16\x48\xe0\x03\x47\x7e\x00"_bytes;
} // namespace

TEST(JxlGainMap, BorrowsSectionsAndDecodesTheAlternateProfileAndImage) {
    auto map = GainMap::parse(bundle).unwrap();
    EXPECT_EQ(map.version, 0_u8);
    EXPECT_TRUE(map.metadata.as_raw_ptr() == bundle.subslice(3_usize, 61_usize).as_raw_ptr());
    ASSERT_TRUE(map.color.is_some());
    EXPECT_TRUE(map.color->grayscale());
    EXPECT_TRUE(map.color->description().transfer_function == Tf::Linear);
    EXPECT_EQ(map.color->encoded_bytes(), "\x14\x2d"_bytes);
    EXPECT_EQ(map.compressed_icc.len(), 59_usize);
    auto profile = map.alternate_icc({ .max_icc_bytes = 192_usize }).unwrap().unwrap();
    EXPECT_EQ(profile.bytes().len(), 192_usize);
    EXPECT_EQ(profile.view().header().color_space, licolor::icc::gray_space);
    EXPECT_TRUE(licolor::ColorEncoding::from_icc(profile.view()).unwrap().is_gray());
    EXPECT_EQ(map.codestream.len(), 28_usize);
    auto image = lijxl::decode(map.codestream).unwrap();
    EXPECT_EQ(image.pixels.bytes(), "\x00\x7f\xff"_bytes);
    auto exact = map.serialize(bundle.len()).unwrap();
    EXPECT_EQ(exact.as_slice(), bundle);
    map.color    = Some(GainMapColor({ .transfer_function = Tf::Linear }, true));
    auto rebuilt = map.serialize().unwrap();
    EXPECT_EQ(rebuilt.as_slice(), bundle);
}

TEST(JxlGainMap, EditsEachOptionalFieldWithoutChangingTheCodestream) {
    auto map           = GainMap::parse(bundle).unwrap();
    map.metadata       = "opaque"_bytes;
    map.compressed_icc = {};
    map.color          = {};
    auto bytes         = map.serialize().unwrap();
    auto result        = GainMap::parse(bytes.as_slice()).unwrap();
    EXPECT_EQ(result.metadata, "opaque"_bytes);
    EXPECT_TRUE(result.alternate_icc().unwrap().is_none());
    EXPECT_TRUE(result.color.is_none());
    EXPECT_EQ(result.codestream, map.codestream);
    map.color   = Some(GainMapColor({ .transfer_function = Tf::Hlg,
                                      .primaries         = licolor::RgbPrimaries::rec2020(),
                                      .rendering_intent  = licolor::RenderingIntent::Perceptual }));
    auto hdr    = map.serialize().unwrap();
    auto parsed = GainMap::parse(hdr.as_slice()).unwrap();
    ASSERT_TRUE(parsed.color.is_some());
    EXPECT_EQ(parsed.color->encoded_bytes(), "\x90\x67\x00"_bytes);
    EXPECT_TRUE(parsed.color->description().transfer_function == Tf::Hlg);
    EXPECT_TRUE(parsed.color->description().primaries == licolor::RgbPrimaries::rec2020());
    EXPECT_TRUE(parsed.color->description().rendering_intent ==
                licolor::RenderingIntent::Perceptual);
    EXPECT_EQ(parsed.codestream, map.codestream);
    map.compressed_icc = GainMap::parse(bundle).unwrap().compressed_icc;
    map.color          = {};
    auto icc           = map.serialize().unwrap();
    auto icc_only      = GainMap::parse(icc.as_slice()).unwrap();
    EXPECT_TRUE(icc_only.color.is_none());
    EXPECT_EQ(icc_only.compressed_icc, map.compressed_icc);
}

TEST(JxlGainMap, WritesCustomCoordinatesAndGamma) {
    auto map   = GainMap::parse(bundle).unwrap();
    map.color  = Some(GainMapColor({ .transfer_function = Tf::Gamma,
                                     .gamma             = 4500000_u32,
                                     .rendering_intent  = licolor::RenderingIntent::Saturation },
                                   true));
    auto bytes = map.serialize().unwrap();
    auto gamma = GainMap::parse(bytes.as_slice()).unwrap();
    EXPECT_EQ(gamma.color->encoded_bytes(), "\x54\x10\x55\x22\x01"_bytes);
    EXPECT_EQ(gamma.color->description().gamma, 4500000_u32);
    const lijxl::ColorDescription custom { .transfer_function = Tf::Pq,
                                           .white_point       = { .333333_f64, .341234_f64 },
                                           .primaries         = { { .61533_f64, .314123_f64 },
                                                                  { .333333_f64, .629311_f64 },
                                                                  { .15928_f64, .05636_f64 } },
                                           .rendering_intent =
                                               licolor::RenderingIntent::AbsoluteColorimetric };
    map.color = Some(GainMapColor(custom));
    auto rgb  = map.serialize().unwrap();
    auto alt  = GainMap::parse(rgb.as_slice()).unwrap();
    EXPECT_EQ(alt.color->encoded_bytes(),
              "\x20\xa4\xc2\xa2\xc8\xd3\x24\x48\x74\x2c\x59\x58\x26\x15\x16\xe9"
              "\x47\x33\x80\x71\x13\x28\xdc\xd0\x0d"_bytes);
    EXPECT_TRUE(alt.color->description().white_point == custom.white_point);
    EXPECT_TRUE(alt.color->description().primaries == custom.primaries);
    map.color = Some(GainMapColor({ .transfer_function = Tf::Gamma }));
    EXPECT_TRUE(map.serialize().unwrap_err().is_InvalidData());
}

TEST(JxlGainMap, CanSignalAnEmbeddedProfileInTheColorDescription) {
    auto map    = GainMap::parse(bundle).unwrap();
    map.color   = Some(GainMapColor({ .transfer_function = Tf::Icc }, true));
    auto bytes  = map.serialize().unwrap();
    auto parsed = GainMap::parse(bytes.as_slice()).unwrap();
    EXPECT_EQ(parsed.color->encoded_bytes(), "\x06"_bytes);
    EXPECT_TRUE(parsed.color->grayscale());
    EXPECT_TRUE(parsed.color->description().transfer_function == Tf::Icc);
    EXPECT_EQ(parsed.compressed_icc, map.compressed_icc);
    map.compressed_icc = {};
    EXPECT_TRUE(map.serialize().unwrap_err().is_InvalidData());
}

TEST(JxlGainMap, ChecksSectionBoundariesAndDefersCompleteImageAndProfileDecoding) {
    for (usize n {}; n < 132_usize; ++n)
        EXPECT_TRUE(GainMap::parse(bundle.subslice(0_usize, n)).unwrap_err().is_UnexpectedEof());
    auto short_map = GainMap::parse(bundle.subslice(0_usize, 132_usize)).unwrap();
    EXPECT_TRUE(lijxl::Decoder::open(short_map.codestream).unwrap_err().is_UnexpectedEof());
    EXPECT_TRUE(GainMap::parse("\x01"_bytes).unwrap_err().is_Unsupported());
    EXPECT_TRUE(GainMap::parse("\0\0\0\0\xff\xff\xff\xff"_bytes).unwrap_err().is_UnexpectedEof());
    EXPECT_TRUE(GainMap::parse("\0\0\0\0\0\0\0\0XX"_bytes).unwrap_err().is_InvalidData());
    EXPECT_TRUE(GainMap::parse("\0\0\0\1\x81\0\0\0\0\xff\x0a"_bytes).unwrap_err().is_InvalidData());
    auto map = GainMap::parse(bundle).unwrap();
    EXPECT_TRUE(map.serialize(bundle.len() - 1_usize).unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(map.alternate_icc({ .max_icc_bytes = 191_usize }).unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(
        map.alternate_icc({ .max_working_bytes = 1_usize }).unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(map.alternate_icc({ .max_input_bytes = 58_usize }).unwrap_err().is_LimitExceeded());
    map.compressed_icc = "\xff"_bytes;
    auto invalid       = map.serialize().unwrap();
    auto preserved     = GainMap::parse(invalid.as_slice()).unwrap();
    EXPECT_TRUE(preserved.alternate_icc().is_err());
    EXPECT_EQ(preserved.codestream, map.codestream);
}
