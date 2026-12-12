#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
using Tf = lijxl::TransferFunction;

void check_rgb(lijxl::Decoder& decoder, array<f32, 3> expected, usize pixel = 0_usize) {
    auto frame = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.channels, 3_usize);
    ASSERT_EQ(frame.samples.len(), 9_usize);
    for (usize c {}; c < 3_usize; ++c)
        EXPECT_TRUE((frame.samples[3_usize * pixel + c] - expected[c]).abs() < f32(1e-5f));
}
} // namespace

// Small images encoded and independently decoded with libjxl 0.11.2.
TEST(JxlHdr, UsesSourceLuminanceAndRec2020PrimariesForPq) {
    constexpr auto input   = "\xff\x0a\x00\x00\x04\x08\x28\x21\x8f\x1e\xe8\x35\x00\x98\x00\x30"
                             "\x04\x00\x13\x08\x01\x00\x3c\x01\x67\x13\x28\x01\x00\x50\xa1\x32"
                             "\xca\xb8\xc1\xcb\xb9\x9e\x2f\x3f\x74\x58\x4c\xdb\xb8\xce\xd0\x56"
                             "\xdb\x16\x96\x24\x8a\x8c\x63\x93\x74\x02\x87\x24\xb1\x08\x6c\x5c"
                             "\x80\x0c\x00\x60\x8c\x99\x1b\x5b\x26\x0d\x10\x2b\x49\x24\x21\x72"
                             "\x77\xcd\x37\x92\x28\xed\xff\x80\x0d\xe0\x1e\x00\xd0\xc3\x6a\x50"
                             "\x53\x02\x12\x00\x09\x00\x28"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    const auto&    header  = decoder.info();
    EXPECT_TRUE(header.uses_original_color);
    EXPECT_TRUE(header.original_color.primaries == licolor::RgbPrimaries::rec2020());
    EXPECT_TRUE(header.pixel_color().transfer_function == Tf::Pq);
    const auto& tone = header.tone_mapping;
    EXPECT_EQ(tone.intensity_target, f32(4000.f));
    EXPECT_EQ(tone.min_nits, f32(.125f));
    EXPECT_TRUE(tone.relative_to_max_display);
    EXPECT_EQ(tone.linear_below, f32(.125f));
    auto curve = header.transfer_curve().unwrap();
    EXPECT_TRUE((curve.decode(.508078421517399_f64) - .025_f64).abs() < 1e-9_f64);
    check_rgb(decoder, { f32(-.0788051859f), f32(.355387539f), f32(.56089741f) }, 1_usize);
}

TEST(JxlHdr, AccountsForLuminanceInHlg) {
    constexpr auto input   = "\xff\x0a\x00\x00\x04\x08\x28\x21\xcf\x40\xa0\xc7\x00\x60\x02\xc0"
                             "\x10\x00\x13\x08\x01\x00\x1c\x01\x67\x13\x28\x01\x00\x50\xa1\x32"
                             "\xca\xb8\xc1\xcb\xb9\x9e\x2f\x3f\x74\x58\x4c\xdb\xb8\xce\xd0\x56"
                             "\xdb\x16\x96\x24\x8a\x8c\x63\x93\x74\x02\x87\x24\xb1\x04\x6c\x5c"
                             "\x80\x0c\x00\x3c\x60\xe6\xf6\xb6\x3e\x40\xac\x24\x91\x02\xd1\x33"
                             "\x6a\xeb\x00\xf7\xf3\x7f\x60\x03\xa0\x05\x00\x31\x1a\x90\x00"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    EXPECT_TRUE(decoder.info().transfer_function == Tf::Hlg);
    EXPECT_EQ(decoder.info().tone_mapping.intensity_target, f32(1000.f));
    auto linear = licolor::ColorEncoding::rgb(licolor::TransferCurve::linear(),
                                              licolor::RgbPrimaries::rec2020())
                      .unwrap();
    auto transform =
        licolor::ColorTransform::make(decoder.color_encoding().unwrap(), rstd::move(linear))
            .unwrap();
    auto rgb = transform.apply({ .5_f64, .5_f64, .5_f64 });
    EXPECT_TRUE((rgb[1_usize] - (1_f64 / 12_f64).powf(1.2_f64)).abs() < 1e-9_f64);
    check_rgb(decoder, { f32(.0979886204f), f32(.343629569f), f32(.671985626f) });
}

TEST(JxlHdr, AdaptsP3AndCustomWhitePointsBeforeEncoding) {
    constexpr auto dci    = "\xff\x0a\x00\x00\x04\x08\x28\xc1\x34\xf9\x81\xf4\x02\x80\x09\x00"
                            "\x43\x00\x13\x08\x01\x00\x24\x01\x67\x13\x28\x01\x00\x50\xa1\x32"
                            "\xca\xb8\xc1\xcb\xb9\x9e\x2f\x3f\x74\x58\x4c\xdb\xb8\xce\xd0\x56"
                            "\xdb\x16\x96\x24\x8a\x8c\x63\x93\x74\x02\x87\x24\xb1\x08\x6c\x5c"
                            "\x80\x0c\x00\x66\x80\x99\x5b\x9a\x93\x01\x62\x25\x89\x14\x84\xdd"
                            "\xce\xec\xbf\x80\x74\xfc\x1f\x98\x00\xd8\x05\x00\x8d\xa4\x6e\x41"
                            "\x02"_bytes;
    auto           cinema = lijxl::Decoder::open(dci).unwrap();
    EXPECT_TRUE(cinema.info().transfer_function == Tf::Dci);
    EXPECT_TRUE(cinema.info().pixel_color().primaries == licolor::RgbPrimaries::p3());
    EXPECT_TRUE(cinema.info().pixel_color().white_point == licolor::Chromaticity::dci());
    check_rgb(cinema, { f32(.0467561744f), f32(.345916152f), f32(.680315614f) });

    constexpr auto custom  = "\xff\x0a\x00\x00\x04\x08\x28\x41\x88\x91\x51\x21\xc3\x4b\x10\x88"
                             "\x84\x02\xaf\x0b\xa0\x68\x16\x5c\xb5\x00\x2e\x22\xc0\xd4\xe1\x06"
                             "\xd2\x0b\x00\x26\x00\x0c\x01\x00\x13\x08\x01\x00\x1c\x01\x67\x13"
                             "\x28\x01\x00\x50\xa1\x32\xca\xb8\xc1\xcb\xb9\x9e\x2f\x3f\x74\x58"
                             "\x4c\xdb\xb8\xce\xd0\x56\xdb\x16\x96\x24\x8a\x8c\x63\x93\x74\x02"
                             "\x87\x24\xb1\x08\x6c\x5c\x80\x0c\x00\x78\x80\x99\x2b\x57\xa5\x01"
                             "\x62\x25\x89\x24\x88\x9e\x51\xdd\x0c\x70\x5f\xbf\x17\x18\x00\xba"
                             "\x00\x20\xea\x0a\x12"_bytes;
    auto           decoder = lijxl::Decoder::open(custom).unwrap();
    const auto     color   = decoder.info().pixel_color();
    EXPECT_EQ(color.white_point.x, .34567_f64);
    EXPECT_EQ(color.white_point.y, .3585_f64);
    EXPECT_EQ(color.primaries.red.x, .66_f64);
    EXPECT_EQ(color.primaries.green.y, .71_f64);
    EXPECT_EQ(color.primaries.blue.x, .14_f64);
    check_rgb(decoder, { f32(.078635551f), f32(.335847646f), f32(.672591686f) });
}

TEST(JxlHdr, KeepsLosslessDisplayP3InTheDeclaredEncoding) {
    constexpr auto input = "\xff\x0a\x00\x00\x04\x08\x28\x20\x93\x1b\x48\x2f\x00\x98\x00\x30"
                           "\x04\x08\x04\x01\x00\x70\x00\x4b\x12\xc5\x82\x85\x24\x56\x81\x8d"
                           "\xcb\x00\x00\x00\xf8\xf1\x17\x88\x01\x80\x02\x06\x63\x62\x78\x5f"
                           "\x66\x4d\x24"_bytes;
    auto           image = lijxl::decode(input).unwrap();
    EXPECT_TRUE(image.header.pixel_color().white_point == licolor::Chromaticity::d65());
    EXPECT_TRUE(image.header.pixel_color().primaries == licolor::RgbPrimaries::p3());
    EXPECT_TRUE(image.header.transfer_function == Tf::Srgb);
    auto       transform = licolor::ColorTransform::make(image.color_encoding().unwrap(),
                                                         licolor::ColorEncoding::linear_srgb())
                               .unwrap();
    const auto red       = transform.apply({ 1_f64, 0_f64, 0_f64 });
    EXPECT_TRUE((red[0_usize] - 1.224940176_f64).abs() < 1e-8_f64);
    EXPECT_TRUE(red[1_usize] < 0_f64);
    EXPECT_EQ(image.pixels.bytes(),
              "\x00\x00\x58\x16\xaf\xeb\x20\x08\x58\x16\x8f\xe3\x38\x0e\x70\x1c"
              "\xa7\xe9"_bytes);
}

TEST(JxlHdr, PreservesOriginalGrayDescriptionWhenXybOutputsLinearGray) {
    constexpr auto input   = "\xff\x0a\x00\x00\x06\x08\x28\x49\x88\x91\x51\x21\xc3\x8b\x6b\x80"
                             "\xf4\x02\x80\x01\xb0\x44\x00\x13\x08\x01\x00\xfc\x00\x67\x13\x28"
                             "\x01\x00\x50\xa1\x32\xca\xb8\xc1\xcb\xb9\x9e\x2f\x3f\x74\x58\x4c"
                             "\xdb\xb8\xce\xd0\x56\xdb\x16\x96\x24\x8a\x8c\x63\x93\x74\x02\x87"
                             "\x24\xb1\x42\x03\x88\x12\x66\x8e\x33\x58\x95\x24\x52\xa2\xec\xc6"
                             "\x09\x80\x40\x1a\xdf\x37\xb0\x05\x40\x00\x20\x00"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    const auto&    h       = decoder.info();
    EXPECT_TRUE(h.grayscale);
    EXPECT_FALSE(h.uses_original_color);
    EXPECT_TRUE(h.original_color.transfer_function == Tf::Srgb);
    EXPECT_EQ(h.original_color.white_point.x, .34567_f64);
    EXPECT_TRUE(h.original_color.rendering_intent ==
                licolor::RenderingIntent::AbsoluteColorimetric);
    EXPECT_TRUE(h.pixel_color().white_point == licolor::Chromaticity::d65());
    EXPECT_TRUE(h.transfer_function == Tf::Linear);
    EXPECT_TRUE(decoder.color_encoding().unwrap().is_gray());
    EXPECT_FALSE(h.tone_mapping.relative_to_max_display);
    EXPECT_EQ(h.tone_mapping.linear_below, f32(14.f));
    auto frame = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(frame.samples.len(), 4_usize);
    EXPECT_TRUE((frame.samples[3_usize] - f32(.0825802162f)).abs() < f32(1e-5f));
}

TEST(JxlHdr, RejectsInvalidLuminanceAndDegenerateChromaticities) {
    constexpr array<slice<u8>, 8> invalid {
        "\xff\x0a\x00\x00\x04\x08\x28\xa0\xb8\x01\x00\x00\x00\x08\x80\x43"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\xa0\xb8\x81\xfe\x02\xa0\x0d\x80\x43"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\xa0\xb8\x81\xfe\xa2\xfe\x0a\x80\x43"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\xa0\xb8\x81\xfe\x02\xa0\x09\xc0\x4b"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\xa0\xb8\x81\xfe\x02\xa0\x09\x00\x44"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\xa0\xb8\x01\xe0\x03\xa0\x09\x80\x43"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\x40\x08\x5f\x31\x00\x00\x20\x6e\xa0"
        "\xbf\x00\x68\x02\xe0\x10"_bytes,
        "\xff\x0a\x00\x00\x04\x08\x28\x20\x41\x00\xc4\x09\x44\x42\x02\x20"
        "\x4e\x20\x12\x12\x00\x71\x02\x91\x10\x37\xd0\x5f\x00\x34\x01\x70"
        "\x08"_bytes
    };
    for (const auto header : invalid)
        EXPECT_TRUE(lijxl::Decoder::open(header).unwrap_err().is_InvalidData());
}
