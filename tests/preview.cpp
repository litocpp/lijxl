#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
// Orientation 6 applies separately to the 3x2 preview and 1x2 main image.
constexpr auto oriented    = "\xff\x0a\x08\x00\x00\x58\x11\x00\x01\xd6\x04\x08\x08\x10\x00\x9c"
                             "\x00\x4b\x18\x8b\x0d\x42\x0a\x06\x63\x0c\xb5\xaa\xfe\xff\xa7\x6c"
                             "\x6e\x6e\x6e\x6e\x9e\x40\x73\x73\x73\x73\xf3\xd4\x9b\x9b\x9b\x9b"
                             "\x9b\x17\xad\xb9\xb9\xb9\xb9\x19\x08\x08\x10\x00\x60\x00\x4b\x18"
                             "\x8b\x0d\x42\x0a\x06\x63\x0c\xb5\xaa\xfe\xff\x67\xf1\x9a\x97\xbd"
                             "\x79\xc3\x34\x6f\xb5\x66"_bytes;
constexpr auto main_pixels = "\x65\x82\x9f\xbc\x5e\x7b\x98\xb5"_bytes;

// div8 with a 3:2 aspect ratio gives a preview larger than the main image.
constexpr auto large_preview = "\xff\x0a\x00\x00\x00\x08\x43\x88\x09\x08\x02\x01\x00\x0c\x00\x4b"
                               "\x20\x18\x08\x02\x01\x00\x4c\x00\x4b\x18\x8b\x0d\x42\x0a\x06\x63"
                               "\x0c\xb5\xaa\xfe\xff\x67\xf1\x96\x7d\xc3\x00"_bytes;

auto with_preview_header(slice<u8> header) -> Vec<u8> {
    Vec<u8> data;
    data.extend_from_slice(oriented.subslice(0_usize, 11_usize));
    data.extend_from_slice(header);
    data.extend_from_slice(oriented.subslice(15_usize, oriented.len() - 15_usize));
    return data;
}
} // namespace

TEST(JxlPreview, ReturnsAnIndependentOrientedImageOnce) {
    auto decoder = lijxl::Decoder::open(oriented).unwrap();
    ASSERT_TRUE(decoder.info().preview.is_some());
    EXPECT_EQ(decoder.info().preview->width, 2_u32);
    EXPECT_EQ(decoder.info().preview->height, 3_u32);
    auto preview = decoder.preview().unwrap().unwrap();
    EXPECT_TRUE(decoder.preview().unwrap().is_none());
    EXPECT_EQ(decoder.info().width, 2_u32);
    EXPECT_EQ(decoder.info().height, 1_u32);
    auto image = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(image.pixels.bytes(), main_pixels);
    EXPECT_TRUE(decoder.next_frame().unwrap().is_none());
    EXPECT_EQ(preview.pixels.width(), 2_u32);
    EXPECT_EQ(preview.pixels.height(), 3_u32);
    EXPECT_EQ(preview.pixels.bytes(),
              "\x0a\x27\x44\x61\x03\x20\x3d\x5a\x11\x2e\x4b\x68\x0a\x27\x44\x61"
              "\x18\x35\x52\x6f\x11\x2e\x4b\x68"_bytes);
}

TEST(JxlPreview, UsesTheSelectedDestinationForPreviewAndImage) {
    auto decoder = lijxl::Decoder::open(oriented).unwrap();
    ASSERT_TRUE(decoder.set_output_color({}, true).is_ok());
    auto preview = decoder.preview().unwrap().unwrap();
    EXPECT_TRUE(preview.pixels.format() == licolor::PixelFormat::GrayAlpha8);
    EXPECT_EQ(preview.pixels.bytes().len(), 12_usize);
    EXPECT_EQ(preview.pixels.bytes()[1_usize], 0x61_u8);
    EXPECT_TRUE(
        decoder.set_output_color(lijxl::ColorDescription {}).unwrap_err().is_InvalidState());
    auto main = decoder.next_frame().unwrap().unwrap();
    EXPECT_TRUE(main.pixels.format() == licolor::PixelFormat::GrayAlpha8);
    EXPECT_EQ(main.pixels.bytes().len(), 4_usize);
    EXPECT_EQ(main.pixels.bytes()[1_usize], main_pixels[3_usize]);
}

TEST(JxlPreview, SkipsAbsentOrUnrequestedPreviews) {
    constexpr auto absent  = "\xff\x0a\x08\x00\x00\x58\x60\x4d\x08\x08\x10\x00\x60\x00\x4b\x18"
                             "\x8b\x0d\x42\x0a\x06\x63\x0c\xb5\xaa\xfe\xff\x67\xf1\x9a\x97\xbd"
                             "\x79\xc3\x34\x6f\xb5\x66"_bytes;
    auto           decoder = lijxl::Decoder::open(absent, { .max_frames = 1_usize }).unwrap();
    EXPECT_TRUE(decoder.info().preview.is_none());
    EXPECT_TRUE(decoder.preview().unwrap().is_none());
    auto still = rstd::move(decoder).decode().unwrap();
    EXPECT_EQ(still.pixels.bytes(), main_pixels);

    // The preview section is empty. Only its header and TOC are needed to skip it.
    constexpr auto empty_preview =
        "\xff\x0a\x08\x00\x00\x58\x11\x00\x01\xd6\x04\x08\x08\x10\x00\x00"
        "\x00\x08\x08\x10\x00\x60\x00\x4b\x18\x8b\x0d\x42\x0a\x06\x63\x0c"
        "\xb5\xaa\xfe\xff\x67\xf1\x9a\x97\xbd\x79\xc3\x34\x6f\xb5\x66"_bytes;
    auto skip  = lijxl::Decoder::open(empty_preview).unwrap();
    auto frame = skip.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes(), main_pixels);
    EXPECT_TRUE(skip.preview().unwrap().is_none());
    auto take = lijxl::Decoder::open(empty_preview).unwrap();
    EXPECT_TRUE(take.preview().is_err());
    EXPECT_TRUE(take.next_frame().unwrap_err().is_InvalidState());
}

TEST(JxlPreview, LimitsDecodedPixelsAndCountsSkippedFrames) {
    auto main = lijxl::decode(large_preview, { .max_output_bytes = 3_usize, .max_frames = 2_usize })
                    .unwrap();
    EXPECT_EQ(main.pixels.bytes(), "\x5e\x7b\x98"_bytes);
    ASSERT_TRUE(main.header.preview.is_some());
    EXPECT_EQ(main.header.preview->width, 192_u32);
    EXPECT_EQ(main.header.preview->height, 128_u32);
    EXPECT_TRUE(
        lijxl::decode(large_preview, { .max_frames = 1_usize }).unwrap_err().is_LimitExceeded());
    auto limited =
        lijxl::Decoder::open(large_preview, { .max_output_bytes = 73727_usize }).unwrap();
    EXPECT_TRUE(limited.preview().unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(limited.preview().unwrap_err().is_InvalidState());

    auto decoder =
        lijxl::Decoder::open(large_preview, { .max_output_bytes = 73728_usize }).unwrap();
    auto preview = decoder.preview().unwrap().unwrap();
    EXPECT_EQ(preview.pixels.width(), 192_u32);
    EXPECT_EQ(preview.pixels.height(), 128_u32);
    EXPECT_EQ(preview.pixels.bytes().len(), 73728_usize);
    auto still = rstd::move(decoder).decode().unwrap();
    EXPECT_EQ(still.pixels.bytes(), main.pixels.bytes());
}

TEST(JxlPreview, UsesSeparateNoiseSeedsForPreviewAndMainImage) {
    constexpr auto input   = "\xff\x0a\x00\x00\x04\x08\x01\x80\x00\x62\x02\x18\x20\x10\x00\x44"
                             "\x00\x47\x60\xd0\x2d\x40\x0e\x84\x63\x12\x32\x4b\x38\x29\x48\x02"
                             "\x20\x18\x18\x20\x10\x00\x44\x00\x47\x60\xd0\x2d\x40\x0e\x84\x63"
                             "\x12\x32\x4b\x38\x29\x48\x02\x20\x18"_bytes;
    auto           decoder = lijxl::Decoder::open(input).unwrap();
    auto           preview = decoder.preview().unwrap().unwrap();
    EXPECT_EQ(preview.pixels.bytes(), "\x90\x9d\x9d\x70\x63\x63"_bytes);
    auto main = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(main.pixels.bytes(), "\x84\x87\x87\x7c\x78\x78\x80\x80\x80"_bytes);
    auto skipped = lijxl::decode(input).unwrap();
    EXPECT_EQ(main.pixels.bytes(), skipped.pixels.bytes());
}

TEST(JxlPreview, KeepsPreviewOutsideAnimationTimeline) {
    constexpr auto animation = "\xff\x0a\x00\x00\x02\x08\x01\x00\x20\x00\x31\x01\x08\x02\x02\x04"
                               "\x00\x48\x00\x4b\x18\x8b\x0d\x42\x0a\x06\x63\x0c\xb5\xaa\xfe\xff"
                               "\xa7\x9c\xc0\xd4\x01\x08\x02\x0e\x00\x00\x58\x00\x4b\x18\x8b\x0d"
                               "\x42\x0a\x06\x63\x0c\xb5\xaa\xfe\xff\x67\xf1\x9a\x97\xbd\x79\xc3"
                               "\x34\x03\x08\x02\x1a\x04\x00\x54\x00\x4b\x18\x8b\x0d\x42\x0a\x06"
                               "\x63\x0c\xb5\xaa\xfe\xff\x67\xb2\xcd\xcb\xd4\xbc\xc0\xcd"_bytes;
    auto           decoder   = lijxl::Decoder::open(animation).unwrap();
    EXPECT_TRUE(decoder.info().animation.is_some());
    auto preview = decoder.preview().unwrap().unwrap();
    EXPECT_EQ(preview.pixels.bytes(), "\x03\x20\x3d"_bytes);
    auto first = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(first.info.duration, 3_u32);
    EXPECT_FALSE(first.info.is_last);
    EXPECT_EQ(first.pixels.bytes(), "\x5e\x7b\x98\x65\x82\x9f"_bytes);
    auto last = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(last.info.duration, 6_u32);
    EXPECT_TRUE(last.info.is_last);
    EXPECT_EQ(last.pixels.bytes(), "\x36\x53\x70\x3d\x5a\x77"_bytes);
    EXPECT_TRUE(decoder.next_frame().unwrap().is_none());
    auto still = lijxl::decode(animation).unwrap();
    EXPECT_EQ(still.pixels.bytes(), first.pixels.bytes());
}

TEST(JxlPreview, ValidatesHeadersEvenWhenSkipping) {
    for (auto header : {
             "\x0e\x08\x10\x00"_bytes,                     // SkipProgressive.
             "\x08\x88\x00\x00\xc0\x00\x02\x10\x00"_bytes, // Explicit 3x2 crop.
             "\x08\x08\x41\x00\x00"_bytes,                 // Color blend.
             "\x08\x08\x44\x00\x00"_bytes,                 // Alpha blend.
         }) {
        auto invalid = with_preview_header(header);
        EXPECT_TRUE(lijxl::decode(invalid.as_slice()).unwrap_err().is_InvalidData());
    }
}

TEST(JxlPreview, DistinguishesTruncatedPreviewFromMissingMainFrame) {
    auto incomplete = oriented.subslice(0_usize, 55_usize);
    auto decoder    = lijxl::Decoder::open(incomplete).unwrap();
    EXPECT_TRUE(decoder.preview().unwrap_err().is_UnexpectedEof());
    EXPECT_TRUE(lijxl::decode(incomplete).unwrap_err().is_UnexpectedEof());

    auto only = lijxl::Decoder::open(oriented.subslice(0_usize, 56_usize)).unwrap();
    EXPECT_TRUE(only.preview().unwrap().is_some());
    EXPECT_TRUE(only.next_frame().unwrap_err().is_UnexpectedEof());
}

TEST(JxlPreview, StreamsBeforeMainFrame) {
    using Kind   = lijxl::EventKind;
    auto decoder = lijxl::Decoder::stream().unwrap();
    decoder.feed(oriented.subslice(0_usize, 57_usize)).unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    auto preview = decoder.process().unwrap();
    ASSERT_TRUE(preview.kind == Kind::Preview);
    EXPECT_EQ(preview.frame->pixels.height(), 3_u32);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::NeedInput);
    decoder.feed(oriented.subslice(57_usize, oriented.len() - 57_usize)).unwrap();
    decoder.close_input().unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    auto frame = decoder.process().unwrap();
    ASSERT_TRUE(frame.kind == Kind::Frame);
    EXPECT_EQ(frame.frame->pixels.bytes(), main_pixels);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
}

TEST(JxlPreview, OmitsUnrequestedPreviewPixelsUnderTheMainOutputLimit) {
    auto decoder =
        lijxl::Decoder::open(
            large_preview, { .max_output_bytes = 3_usize }, {}, { .preview_events = false })
            .unwrap();
    using Kind = lijxl::EventKind;
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Frame);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
}
