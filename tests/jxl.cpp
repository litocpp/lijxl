#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;
using Format = licolor::PixelFormat;

namespace
{
// Independent lossless streams from libjxl 0.11.2 at effort 7.
constexpr auto rgb         = "\xff\x0a\x08\x40\x10\x09\x08\x04\x01\x00\x80\x00\x4b\x18\x8b\x15"
                             "\x0a\x1d\x83\xf3\x4e\x93\x5c\xff\x05\xc2\x00\xf0\xc0\xf7\x40\x53"
                             "\x76\xa5\x5a\xfb\x4d\x41\x52\x6b\x92\xa1\x28\x03"_bytes;
constexpr auto rgb_pixels  = "\x07\x32\x5d\x88\xb3\xde\x09\x34\x5f\x8a\xb5\xe0\x0b\x36\x61\x8c"
                             "\xb7\xe2"_bytes;
constexpr auto gray_groups = "\x00\x00\x00\x0c\x4a\x58\x4c\x20\x0d\x0a\x87\x0a\x00\x00\x00\x14"
                             "\x66\x74\x79\x70\x6a\x78\x6c\x20\x00\x00\x00\x00\x6a\x78\x6c\x20"
                             "\x00\x00\x00\x79\x6a\x78\x6c\x63\xff\x0a\x80\x80\x00\x04\x08\x8a"
                             "\x1b\x01\x08\x02\x01\x00\x9c\x00\x00\x00\xc0\x05\x5c\x40\x01\x4b"
                             "\x38\x41\x75\x0b\x76\x07\x9c\xe2\xe0\x5a\x61\xfa\xfe\xdb\xa3\xa0"
                             "\xa0\xa0\xa0\xa4\x8b\x82\x51\x44\x81\x22\x8c\x8e\x31\x86\x6d\x6d"
                             "\x54\x0e\x00\xc0\x04\x00\xe3\xb5\x43\x00\x20\xbe\xf0\xbf\xd0\xcd"
                             "\xff\xff\xff\xd5\xec\xff\xff\xff\x1f\x30\xf8\xff\x0f\xe3\xb5\x43"
                             "\x00\x20\xbe\xf0\xbf\xd0\xcd\xff\xff\xff\xd5\xec\xff\xff\xff\x1f"
                             "\x30\xf8\xff\x0f\x03\xa0\xe8\x06\x00"_bytes;
constexpr auto rgba16      = "\x00\x00\x00\x0c\x4a\x58\x4c\x20\x0d\x0a\x87\x0a\x00\x00\x00\x14"
                             "\x66\x74\x79\x70\x6a\x78\x6c\x20\x00\x00\x00\x00\x6a\x78\x6c\x20"
                             "\x00\x00\x00\x09\x6a\x78\x6c\x6c\x0a\x00\x00\x00\x5c\x6a\x78\x6c"
                             "\x63\xff\x0a\x08\x40\xfc\x08\x7e\x80\x04\x08\x10\x10\x00\x14\x01"
                             "\x4b\x18\x8b\x15\x42\x0a\xa2\x9d\xaf\x01\xd4\xba\x2e\x20\x06\x40"
                             "\x93\x79\x20\x00\x28\x08\x2c\xcc\x27\x88\x96\x93\xff\xa7\x67\xfa"
                             "\xe5\xdd\x05\x71\xa1\xe3\xdf\x54\x15\x4e\x4e\x33\x50\x4b\x71\xe9"
                             "\x9e\x3d\x3f\xc0\xc2\x6e\xac\x6c\x20\x00\xfa\x82\xaa\x57\xa5\x01"
                             "\x2b\x2b\x8f\x92\x12"_bytes;
constexpr auto rgba16_pixels =
    "\x07\x32\x5d\x88\xb3\xde\x09\x34\x5f\x8a\xb5\xe0\x0b\x36\x61\x8c"
    "\xb7\xe2\x0d\x38\x63\x8e\xb9\xe4\x0f\x3a\x65\x90\xbb\xe6\x11\x3c"
    "\x67\x92\xbd\xe8\x13\x3e\x69\x94\xbf\xea\x15\x40\x6b\x96\xc1\xec"_bytes;
constexpr auto container_header = "\x00\x00\x00\x0cJXL \x0d\x0a\x87\x0a\x00\x00\x00\x14"
                                  "ftypjxl \x00\x00\x00\x00jxl "_bytes;

auto fragmented() -> Vec<u8> {
    Vec<u8> bytes;
    bytes.extend_from_slice(container_header);
    bytes.extend_from_slice("\x00\x00\x00\x0fjxlp\x00\x00\x00\x00"_bytes);
    bytes.extend_from_slice(rgb.subslice(usize(), usize(3)));
    bytes.extend_from_slice("\x00\x00\x00\x01"
                            "free\x00\x00\x00\x00\x00\x00\x00\x10"_bytes);
    bytes.extend_from_slice("\x00\x00\x00\x00jxlp\x80\x00\x00\x01"_bytes);
    bytes.extend_from_slice(rgb.subslice(usize(3), rgb.len() - usize(3)));
    return bytes;
}
} // namespace

TEST(Jxl, DetectsSignatures) {
    EXPECT_TRUE(lijxl::matches_signature(rgb.subslice(usize(), usize(2))));
    EXPECT_TRUE(lijxl::matches_signature(container_header.subslice(usize(), usize(12))));
    EXPECT_FALSE(lijxl::matches_signature("\xff"_bytes));
    EXPECT_FALSE(lijxl::matches_signature("\xff\xd8"_bytes));
    EXPECT_FALSE(lijxl::matches_signature(container_header.subslice(usize(), usize(11))));
    EXPECT_TRUE(lijxl::decode("invalid"_bytes).unwrap_err().is_InvalidData());
}

TEST(Jxl, ReadsMetadataAndConsumesDecoderOnce) {
    auto opened = lijxl::Decoder::open(rgb);
    ASSERT_TRUE(opened.is_ok());
    auto decoder = opened.unwrap();
    EXPECT_TRUE(decoder.original_icc().is_none());
    EXPECT_FALSE(decoder.color_encoding().unwrap().is_gray());
    EXPECT_EQ(decoder.info().width, u32(3));
    EXPECT_EQ(decoder.info().height, u32(2));
    EXPECT_TRUE(decoder.info().pixel_format() == Format::Rgb8);
    auto decoded = rstd::move(decoder).decode();
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), rgb_pixels);
    EXPECT_TRUE(rstd::move(decoder).decode().unwrap_err().is_InvalidState());
}

TEST(Jxl, DecodesLevel10RgbaInBigEndianOrder) {
    auto decoded = lijxl::decode(rgba16);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_TRUE(decoded->header.alpha);
    EXPECT_EQ(decoded->header.bits_per_sample, u8(16));
    EXPECT_TRUE(decoded->pixels.format() == Format::Rgba16);
    EXPECT_EQ(decoded->pixels.bytes(), rgba16_pixels);
}

TEST(Jxl, ReconstructsGradientAcrossGroupBoundaries) {
    auto decoded = lijxl::decode(gray_groups);
    ASSERT_TRUE(decoded.is_ok());
    ASSERT_EQ(decoded->pixels.width(), u32(513));
    ASSERT_EQ(decoded->pixels.height(), u32(17));
    ASSERT_TRUE(decoded->pixels.format() == Format::Gray8);
    const auto bytes = decoded->pixels.bytes();
    for (unsigned y = 0; y < 17; ++y)
        for (unsigned x = 0; x < 513; ++x)
            EXPECT_EQ(bytes[usize(y * 513 + x)], u8((x + 3 * y) & 255));
}

TEST(Jxl, ReadsPermutedSectionsAndPaddedGlobalGroup) {
    constexpr auto strip   = "\xff\x0a\x00\x80\x00\x10\x08\x8a\x1b\x01\x08\x02\x01\x28\xc7\x27"
                             "\x0d\x84\x49\x68\x94\x00\x00\x38\x80\x03\x38\x80\x03\x38\x80\x03"
                             "\x38\x80\x03\x00\x80\x02\x00\x00\x89\x24\x51\x2c\x58\x48\x02\x00"
                             "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                             "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x22\x49\x14"
                             "\x0b\x16\x4c\x62\x99\xf0\x0f\x19\x6c\x39\x23\x22\x49\x14\x0b\x16"
                             "\x4c\x62\x99\xf0\x0f\x19\x6c\x39\x23\x22\x49\x14\x0b\x16\x4c\x62"
                             "\x99\xf0\x0f\x19\x6c\x39\x23\x22\x49\x14\x0b\x16\x4c\x62\x99\xf0"
                             "\x0f\x19\x6c\x39\x23\x22\x49\x14\x0b\x16\x4c\x62\x99\xf0\x0f\x19"
                             "\x6c\x39\x23\x22\x49\x14\x0b\x16\x4c\x62\x99\xf0\x0f\x19\x6c\x39"
                             "\x23\x22\x49\x14\x0b\x16\x4c\x62\x99\xf0\x0f\x19\x6c\x39\x23\x22"
                             "\x49\x14\x0b\x16\x4c\x62\x99\xf0\x0f\x19\x6c\x39\x23\x22\x49\x14"
                             "\x0b\x16\x92\x58\x23\x46\x00"_bytes;
    auto           decoded = lijxl::decode(strip);
    ASSERT_TRUE(decoded.is_ok());
    const auto bytes = decoded->pixels.bytes();
    ASSERT_EQ(bytes.len(), usize(2049));
    for (usize i {}; i < usize(2048); ++i) ASSERT_EQ(bytes[i], u8(41));
    EXPECT_EQ(bytes[usize(2048)], u8(224));
}

TEST(Jxl, RecoversRepeatingPaletteColors) {
    constexpr auto stream  = "\xff\x0a\xe0\x00\x48\x80\x48\x08\x04\x01\x00\x18\x01\x4b\x28\x34"
                             "\x16\xbe\xf6\x52\x50\x50\x50\x12\x14\x00\x52\x18\x63\x8c\x51\x31"
                             "\x06\xeb\x43\x3d\x19\x63\x30\x12\xb5\xc2\x18\xc6\x18\xd5\x5e\x20"
                             "\x08\x00\x49\x3a\x10\x0f\xc8\x15\x90\x40\x5a\x0f\x40\xa9\x02\x00"
                             "\xa8\x3a\x50\x78\x35\xb6\x97\x0a\xef\xae\x3a\xa2\xa1\xaa\xc9\xaa"
                             "\x72\xe7\xab"_bytes;
    constexpr auto colors  = "\x00\x00\x00\xfb\x50\x22\x92\xe7\x0f\xc8\xc8\xc8"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    const auto bytes = decoded->pixels.bytes();
    ASSERT_EQ(bytes.len(), usize(37 * 29 * 3));
    for (usize i {}; i < bytes.len(); ++i) ASSERT_EQ(bytes[i], colors[i % colors.len()]);
}

TEST(Jxl, ReadsOrderedFragmentsThroughEof) {
    auto bytes  = fragmented();
    auto opened = lijxl::Decoder::open_reader(rstd::io::Cursor(bytes.as_slice()),
                                              { .max_input_bytes = bytes.len() });
    ASSERT_TRUE(opened.is_ok());
    auto decoder = opened.unwrap();
    bytes.clear();
    EXPECT_EQ(decoder.info().width, u32(3));
    auto decoded = rstd::move(decoder).decode();
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), rgb_pixels);
}

TEST(Jxl, RejectsInvalidAndIncompleteBoxes) {
    auto       bytes       = fragmented();
    const auto last_marker = bytes.len() - (rgb.len() - usize(3)) - usize(4);
    bytes[last_marker]     = u8();
    EXPECT_TRUE(lijxl::decode(bytes.as_slice()).unwrap_err().is_UnexpectedEof());
    bytes[last_marker]            = u8(128);
    bytes[last_marker + usize(3)] = u8();
    EXPECT_TRUE(lijxl::decode(bytes.as_slice()).unwrap_err().is_InvalidData());
    bytes[last_marker + usize(3)] = u8(1);
    bytes[usize(20)]              = u8();
    EXPECT_TRUE(lijxl::decode(bytes.as_slice()).unwrap_err().is_InvalidData());
    Vec<u8> duplicate;
    duplicate.extend_from_slice(gray_groups);
    duplicate.extend_from_slice("\x00\x00\x00\x08jxlc"_bytes);
    EXPECT_TRUE(lijxl::decode(duplicate.as_slice()).unwrap_err().is_InvalidData());
}

TEST(Jxl, RejectsTruncationNonzeroPaddingAndTrailingData) {
    for (auto stream : { rgb, gray_groups, rgba16 }) {
        for (usize n {}; n < stream.len(); ++n)
            ASSERT_TRUE(lijxl::decode(stream.subslice(usize(), n)).is_err());
    }
    Vec<u8> bytes;
    bytes.extend_from_slice(rgb);
    bytes[usize(11)] = u8(128);
    EXPECT_TRUE(lijxl::decode(bytes.as_slice()).unwrap_err().is_InvalidData());
    bytes[usize(11)] = u8();
    bytes.push(u8());
    EXPECT_TRUE(lijxl::decode(bytes.as_slice()).unwrap_err().is_InvalidData());
}

TEST(Jxl, ReportsMissingFrameAfterXybHeader) {
    auto opened = lijxl::Decoder::open("\xff\x0a\x60\x00\x10\x0c"_bytes);
    ASSERT_TRUE(opened.is_ok());
    auto decoder = opened.unwrap();
    EXPECT_EQ(decoder.info().width, u32(9));
    EXPECT_EQ(decoder.info().height, u32(13));
    EXPECT_TRUE(rstd::move(decoder).decode().unwrap_err().is_UnexpectedEof());
}

TEST(Jxl, EnforcesSeparateInputOutputAndWorkingLimits) {
    const auto short_limit = rgb.len() - usize(1);
    auto       input       = lijxl::decode(rgb, { .max_input_bytes = short_limit });
    EXPECT_TRUE(input.unwrap_err().is_LimitExceeded());
    auto reader =
        lijxl::Decoder::open_reader(rstd::io::Cursor(rgb), { .max_input_bytes = short_limit });
    EXPECT_TRUE(reader.unwrap_err().is_LimitExceeded());
    auto raster = lijxl::Decoder::open(rgb, { .max_output_bytes = rgb_pixels.len() - usize(1) });
    EXPECT_TRUE(raster.unwrap_err().is_LimitExceeded());
    auto scratch = lijxl::decode(rgb, { .max_working_bytes = usize(1) });
    EXPECT_TRUE(scratch.unwrap_err().is_LimitExceeded());
    auto parts = fragmented();
    auto join =
        lijxl::Decoder::open(parts.as_slice(), { .max_working_bytes = rgb.len() - usize(1) });
    EXPECT_TRUE(join.unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(
        lijxl::decode(rgb, { .max_input_bytes = rgb.len(), .max_output_bytes = rgb_pixels.len() })
            .is_ok());
}

TEST(Jxl, SeparatesOutputStorageAndReleasesWorkspace) {
    using rstd::alloc::BudgetAllocator;
    using rstd::alloc::SharedAllocator;
    auto working = BudgetAllocator<>::try_make(usize(1024 * 1024)).unwrap();
    auto output  = BudgetAllocator<>::try_make(usize(1024)).unwrap();
    {
        auto opened = lijxl::Decoder::open(rgb, {}, SharedAllocator::make(working.clone()));
        ASSERT_TRUE(opened.is_ok());
        auto decoder = opened.unwrap();
        auto decoded = rstd::move(decoder).decode(SharedAllocator::make(output.clone()));
        ASSERT_TRUE(decoded.is_ok());
        EXPECT_EQ(working.statistics().live_bytes, usize());
        EXPECT_EQ(output.statistics().live_bytes, rgb_pixels.len());
        EXPECT_EQ(decoded->pixels.bytes(), rgb_pixels);
    }
    EXPECT_EQ(output.statistics().live_bytes, usize());
    auto tiny   = BudgetAllocator<>::try_make(usize(1)).unwrap();
    auto failed = lijxl::decode(rgb, {}, SharedAllocator::make(tiny.clone()));
    EXPECT_TRUE(failed.unwrap_err().is_Allocation());
    auto decoder = lijxl::Decoder::open(rgb).unwrap();
    EXPECT_TRUE(rstd::move(decoder)
                    .decode(SharedAllocator::make(tiny.clone()))
                    .unwrap_err()
                    .is_Allocation());
}

TEST(Jxl, EncodesAllIntegerFormatsWithPaddedRows) {
    for (auto format : { Format::Gray8,
                         Format::GrayAlpha8,
                         Format::Rgb8,
                         Format::Rgba8,
                         Format::Gray16,
                         Format::GrayAlpha16,
                         Format::Rgb16,
                         Format::Rgba16 }) {
        const auto width = usize(3) * licolor::pixel_bytes(format);
        const auto wide  = licolor::pixel_layout(format).bytes_per_sample == usize(2);
        Vec<u8>    padded, packed;
        for (usize row {}; row < usize(2); ++row) {
            const auto source = rgba16_pixels.subslice(row * usize(24), width);
            packed.extend_from_slice(source);
            padded.extend_from_slice(source);
            if (row == usize()) padded.extend_from_slice("\x99\x99\x99"_bytes);
        }
        const licolor::PixelView view {
            u32(3), u32(2), format, width + usize(3), padded.as_slice()
        };
        for (bool force : { false, true }) {
            auto encoded = lijxl::encode(view, { .container = force });
            ASSERT_TRUE(encoded.is_ok());
            const auto stream = encoded->as_slice();
            EXPECT_TRUE(lijxl::matches_signature(stream));
            if (wide || force)
                EXPECT_EQ(stream.subslice(usize(), container_header.len()), container_header);
            else
                EXPECT_EQ(stream.subslice(usize(), usize(2)), "\xff\x0a"_bytes);
            if (wide) EXPECT_EQ(stream.subslice(usize(36), usize(5)), "jxll\x0a"_bytes);
            auto decoded = lijxl::decode(stream);
            ASSERT_TRUE(decoded.is_ok());
            EXPECT_TRUE(decoded->pixels.format() == format);
            EXPECT_EQ(decoded->pixels.bytes(), packed.as_slice());
        }
    }
}

TEST(Jxl, EncodesPartialGroupsAndTransparentPixels) {
    Vec<u8> pixels;
    for (unsigned i = 0; i < 515 * 257; ++i) {
        pixels.push(u8(i & 255));
        pixels.push(u8((i >> 8) & 255));
        pixels.push(u8(255 - (i & 255)));
        pixels.push(u8());
    }
    auto encoded =
        lijxl::encode({ u32(515), u32(257), Format::Rgba8, usize(515 * 4), pixels.as_slice() });
    ASSERT_TRUE(encoded.is_ok());
    // Enough for a 256x256 group, but not four full-size integer planes.
    auto decoded = lijxl::decode(encoded->as_slice(), { .max_working_bytes = usize(1536 * 1024) });
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels.as_slice());
}

TEST(Jxl, EnforcesExactEncodedSizeAndValidViews) {
    const licolor::PixelView view { u32(1), u32(1), Format::Gray16, usize(2), "\xff\xff"_bytes };
    auto                     bytes   = lijxl::encode(view).unwrap();
    auto                     decoded = lijxl::decode(bytes.as_slice()).unwrap();
    EXPECT_EQ(decoded.pixels.bytes(), view.bytes);
    EXPECT_TRUE(lijxl::encode(view, { .max_output_bytes = bytes.len() }).is_ok());
    auto limited = lijxl::encode(view, { .max_output_bytes = bytes.len() - usize(1) });
    EXPECT_TRUE(limited.unwrap_err().is_LimitExceeded());
    auto invalid = lijxl::encode({ u32(1), u32(1), Format::Rgb8, usize(2), rgb_pixels });
    EXPECT_TRUE(invalid.unwrap_err().is_InvalidData());
    auto cmyk = lijxl::encode({ u32(1), u32(1), Format::Cmyk8, usize(4), rgb_pixels });
    EXPECT_TRUE(cmyk.unwrap_err().is_Unsupported());
    EXPECT_TRUE(lijxl::encode({ u32(1), u32(1), Format::Cmyk16, usize(8), rgb_pixels })
                    .unwrap_err()
                    .is_Unsupported());
}

TEST(JxlStream, DeliversHeadersBeforePixelsAndRequiresEndOfInput) {
    using Kind   = lijxl::EventKind;
    auto decoder = lijxl::Decoder::stream({ .max_input_bytes = rgb.len() }).unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::NeedInput);
    ASSERT_TRUE(decoder.feed(rgb.subslice(0_usize, 6_usize)).is_ok());
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    EXPECT_EQ(decoder.info().width, 3_u32);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::NeedInput);
    ASSERT_TRUE(decoder.feed(rgb.subslice(6_usize, 6_usize)).is_ok());
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    ASSERT_TRUE(decoder.pending_frame().is_some());
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::NeedInput);
    EXPECT_TRUE(decoder.next_frame().unwrap_err().is_InvalidState());
    auto moved = rstd::move(decoder);
    EXPECT_TRUE(decoder.feed({}).unwrap_err().is_InvalidState());
    ASSERT_TRUE(moved.feed(rgb.subslice(12_usize, rgb.len() - 12_usize)).is_ok());
    auto frame = moved.process().unwrap();
    ASSERT_TRUE(frame.kind == Kind::Frame);
    EXPECT_TRUE(moved.pending_frame().is_none());
    EXPECT_EQ(frame.frame->pixels.bytes(), rgb_pixels);
    EXPECT_TRUE(moved.process().unwrap().kind == Kind::NeedInput);
    EXPECT_TRUE(moved.feed("a"_bytes).unwrap_err().is_LimitExceeded());
    ASSERT_TRUE(moved.close_input().is_ok());
    EXPECT_TRUE(moved.feed({}).unwrap_err().is_InvalidState());
    EXPECT_TRUE(moved.close_input().unwrap_err().is_InvalidState());
    EXPECT_TRUE(moved.process().unwrap().kind == Kind::Done);
    EXPECT_TRUE(moved.process().unwrap().kind == Kind::Done);
    EXPECT_EQ(moved.container().codestream(), rgb);
}

TEST(JxlStream, DistinguishesShortInputAndDataAfterTheFinalFrame) {
    using Kind = lijxl::EventKind;
    for (usize n {}; n < rgb.len(); ++n) {
        auto decoder = lijxl::Decoder::stream().unwrap();
        decoder.feed(rgb.subslice(0_usize, n)).unwrap();
        while (decoder.process().unwrap().kind != Kind::NeedInput) {
        }
        decoder.close_input().unwrap();
        EXPECT_TRUE(decoder.process().unwrap_err().is_UnexpectedEof());
        EXPECT_TRUE(decoder.process().unwrap_err().is_InvalidState());
    }
    auto decoder = lijxl::Decoder::stream().unwrap();
    decoder.feed(rgb).unwrap();
    while (decoder.process().unwrap().kind != Kind::Frame) {
    }
    decoder.feed("x"_bytes).unwrap();
    decoder.close_input().unwrap();
    EXPECT_TRUE(decoder.process().unwrap_err().is_InvalidData());
}

TEST(JxlOutput, CropsBeforeSamplingAndOnlyChargesTheSelectedPixels) {
    lijxl::OutputOptions options { .region =
                                       Some(lijxl::PixelRegion { 0_u32, 1_u32, 3_u32, 1_u32 }),
                                   .downsample = 2_u32 };
    auto decoder = lijxl::Decoder::open(rgb, { .max_output_bytes = 6_usize }, {}, options).unwrap();
    EXPECT_EQ(decoder.info().width, 2_u32);
    EXPECT_EQ(decoder.info().height, 1_u32);
    EXPECT_TRUE(decoder.set_output({}).unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(decoder.set_output({ .downsample = 0_u32 }).unwrap_err().is_InvalidData());
    auto cropped = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(cropped.pixels.bytes(), "\x8a\xb5\xe0\x8c\xb7\xe2"_bytes);
    EXPECT_TRUE(decoder.set_output(options).unwrap_err().is_InvalidState());
    auto other  = lijxl::Decoder::open(rgb, {}, {}, options).unwrap();
    auto floats = other.next_frame_f32().unwrap().unwrap();
    EXPECT_EQ(floats.samples.len(), 6_usize);
    for (usize i {}; i < 6_usize; ++i)
        EXPECT_EQ((floats.samples[i] * f32(255.f)).round_ties_even().as_cast<u8>(),
                  cropped.pixels.bytes()[i]);
}

TEST(JxlOutput, ReadsPreparedRowsAndPaddedRegionsWithoutAdvancing) {
    auto         decoder = lijxl::Decoder::open(rgb).unwrap();
    array<u8, 9> row {};
    EXPECT_TRUE(decoder.read_row(0_u32, row.as_mut_slice()).unwrap_err().is_InvalidState());
    ASSERT_TRUE(decoder.prepare_frame().unwrap().is_some());
    decoder.read_row(1_u32, row.as_mut_slice()).unwrap();
    EXPECT_EQ(row.as_slice(), rgb_pixels.subslice(9_usize, 9_usize));
    decoder.read_row(0_u32, row.as_mut_slice()).unwrap();
    EXPECT_EQ(row.as_slice(), rgb_pixels.subslice(0_usize, 9_usize));
    array<u8, 7>          padded {};
    licolor::PixelViewMut dest { 1_u32, 2_u32, Format::Rgb8, 4_usize, padded.as_mut_slice() };
    ASSERT_TRUE(decoder.read_region(1_u32, 0_u32, dest).is_ok());
    EXPECT_EQ(padded.as_slice(), "\x88\xb3\xde\x00\x0b\x36\x61"_bytes);
    EXPECT_TRUE(decoder.read_region(3_u32, 0_u32, dest).unwrap_err().is_InvalidData());
    EXPECT_TRUE(decoder.prepare_frame().unwrap().is_none());
    EXPECT_TRUE(decoder.read_row(0_u32, row.as_mut_slice()).unwrap_err().is_InvalidState());
}

TEST(JxlOutput, OnlyDecodesIndependentGroupsIntersectingTheWindow) {
    auto image = licolor::PixelBuffer::make(257_u32, 257_u32, Format::Gray8, 66049_usize).unwrap();
    auto data  = image.view_mut().bytes;
    for (auto v : data) v = 13_u8;
    data[66048_usize]         = 241_u8;
    auto                bytes = lijxl::encode(image.view()).unwrap();
    lijxl::DecodeLimits limits { .max_working_bytes = 65536_usize };
    EXPECT_TRUE(lijxl::decode(bytes.as_slice(), limits).unwrap_err().is_LimitExceeded());
    limits.max_output_bytes = 1_usize;
    lijxl::OutputOptions options { .region = Some(
                                       lijxl::PixelRegion { 256_u32, 256_u32, 1_u32, 1_u32 }) };
    auto decoder = lijxl::Decoder::open(bytes.as_slice(), limits, {}, options).unwrap();
    auto cropped = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(cropped.pixels.bytes(), "\xf1"_bytes);
}
