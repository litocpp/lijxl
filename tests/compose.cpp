#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
// Lossless libjxl streams and composited float output rounded to 8-bit samples.
constexpr auto patch         = "\xff\x0a\x09\x41\x50\xdc\x08\x0c\x0c\x02\x08\x07\x00\x60\x00\x59"
                               "\x00\x04\x00\x09\x63\xb1\x41\x38\x69\x90\xc8\x6e\x15\x60\x00\x8c"
                               "\x00\x40\x00\x23\x00\x00\x00\x58\x40\x10\x00\x88\x00\x12\x8a\x70"
                               "\x63\x76\x99\xe1\xfe\x77\xaf\x08\x29\xd4\x11\x21\x85\x3a\x22\xa4"
                               "\x25\x8c\xc5\x0a\xc0\x6a\xff\x9f\xc0\xf1\x00\x00\xf5\x2d\x02"_bytes;
constexpr auto layers        = "\xff\x0a\x08\x10\x10\x14\x37\x02\x08\x04\x00\x00\x2c\x00\x4b\x18"
                               "\x8b\x15\x42\xb9\xfc\x61\xe8\x1e\x07\x08\x24\x02\x08\x10\x40\x40"
                               "\x08\x00\x20\x00\x4b\x18\x8b\x15\x42\x39\x3e\x38\x08\xc4\x2d\x00"
                               "\x00\x34\x00\x4b\x18\x8b\x15\x52\x5c\xae\x25\x0f\x74\xcd\xa2\x0d"_bytes;
constexpr auto layers_pixels = "\x08\x18\x39\x87"_bytes;
constexpr auto alpha         = "\xff\x0a\x00\x00\x04\x08\xfe\xa5\x0e\x00\xd4\x60\x51\xdc\x12\x08"
                               "\x10\x60\x81\x00\x00\x54\x00\x4b\x18\x8b\x15\x42\x99\x71\x4c\xca"
                               "\x2e\x70\x00\x60\x00\x60\x68\xfa\xc2\x88\x4a\x15\x08\x90\x08\x00"
                               "\x80\x00\x01\x32\x99\x07\x04\x00\x4c\x00\x4b\x18\x8b\x15\x42\x19"
                               "\x36\x2e\x71\x5f\xe0\x00\x80\x00\x70\x3c\x1d\x9c\x22\x08\x90\x04"
                               "\x00\x80\x00\x01\x43\x4b\x84\x00\x00\x50\x00\x4b\x18\x8b\x15\x0a"
                               "\x1d\xc3\xc6\x25\x8c\xf0\x05\x0e\x00\x08\x00\x2f\xeb\x70\x23"_bytes;
constexpr auto alpha_pixels  = "\x13\x48\x30\x65\x4d\x82\x13\x48\x38\xa9\x56\xc8\x70\xff\x38\x65"
                               "\x56\x82"_bytes;
constexpr auto premul        = "\xff\x0a\x00\x00\x04\x08\xfe\xa5\x0e\x00\xd4\x60\x00\x44\x71\x4b"
                               "\x08\x10\x60\x81\x00\x00\x54\x00\x4b\x18\x8b\x15\x42\x19\x36\x6e"
                               "\x69\x5d\xe0\x00\xc0\x00\x20\x0e\x3a\x3f\x28\x69\x00\x08\x90\x08"
                               "\x00\x80\x00\x01\x32\x99\x07\x04\x00\x54\x00\x4b\x18\x8b\x15\x0a"
                               "\x1d\xc3\xc6\x25\x6c\xec\x0b\x1c\x00\x10\x00\xfa\xfc\x6d\x14\x01"
                               "\x08\x90\x04\x00\x80\x00\x01\x43\x4b\x84\x00\x00\x54\x00\x4b\x18"
                               "\x8b\x15\x0a\x1d\xc3\xc6\x25\x8c\xed\x0b\x1c\x00\x10\x00\x9a\xf9"
                               "\xfa\x2e\x02"_bytes;
constexpr auto premul_pixels = "\x0e\x48\x1e\x65\x25\x82\x0e\x48\x21\xa9\x27\xc8\x1b\xff\x37\x65"
                               "\x3c\x82"_bytes;
constexpr auto modes         = "\xff\x0a\x00\x70\xc1\xbf\xd4\x01\x80\x1a\x04\xc5\x2d\x01\x08\x04"
                               "\x09\x00\x00\x24\x00\x4b\x18\x8b\x15\x42\x31\x3c\x46\x03\x08\x44"
                               "\x29\x40\x00\x00\x24\x00\x4b\x18\x8b\x15\x42\xb9\xfc\x89\xd3\x08"
                               "\xc4\xd5\x01\x01\x00\x28\x00\x4b\x18\x8b\x15\xc2\x41\x19\x4e\x25"
                               "\x0d\x08\xc4\x24\x01\x01\x00\x28\x00\x4b\x18\x8b\x15\xc2\x49\x59"
                               "\x4e\x0e\x1a\x08\x84\x5a\x10\x00\x28\x00\x4b\x18\x8b\x15\xc2\x49"
                               "\x59\x4e\x37\x1a"_bytes;
constexpr auto modes_pixels  = "\x13\x30\x4f\x89\x1f\x46\xad\xf1\xb7\xd4"_bytes;
auto           matches_frames(slice<u8> stream, slice<u8> expected, usize size) -> bool {
    auto opened = lijxl::Decoder::open(stream);
    if (opened.is_err()) return false;
    auto decoder = opened.unwrap();
    for (usize start {}; start < expected.len(); start += size) {
        auto decoded = decoder.next_frame();
        if (decoded.is_err()) return false;
        auto frame = decoded.unwrap();
        if (frame.is_none() || frame->pixels.bytes() != expected.subslice(start, size))
            return false;
    }
    auto end = decoder.next_frame();
    return end.is_ok() && end->is_none();
}
} // namespace

TEST(JxlCompose, AppliesRepeatedPatchesFromAReferenceOnlyFrame) {
    auto decoded = lijxl::decode(patch);
    ASSERT_TRUE(decoded.is_ok());
    const auto pixels = decoded->pixels.bytes();
    ASSERT_EQ(pixels.len(), usize(60 * 40));
    for (unsigned i = 0; i < 60 * 40; ++i) {
        const auto x = i % 20, y = i / 60 % 20;
        const auto ink =
            x >= 6 && x <= 12 && y >= 6 && y <= 13 && (x <= 7 || x >= 11 || y <= 7 || y == 10);
        ASSERT_EQ(pixels[usize(i)], u8(ink ? 205 : 34));
    }
    EXPECT_TRUE(lijxl::decode(patch.subslice(usize(), patch.len() - usize(1))).is_err());
    Vec<u8> missing;
    missing.extend_from_slice(patch);
    missing[usize(11)] = u8(6); // Save to slot 2 while the patches still read slot 3.
    EXPECT_TRUE(lijxl::decode(missing.as_slice()).unwrap_err().is_InvalidData());
}

TEST(JxlCompose, CombinesZeroDurationLayersIntoOneStillImage) {
    auto decoded = lijxl::decode(layers);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_TRUE(decoded->header.animation.is_none());
    EXPECT_EQ(decoded->pixels.bytes(), layers_pixels);
}

TEST(JxlCompose, BlendsCroppedFramesUsingSeparateColorAndAlphaReferences) {
    EXPECT_TRUE(matches_frames(alpha, alpha_pixels, usize(6)));
    EXPECT_TRUE(matches_frames(premul, premul_pixels, usize(6)));
}

TEST(JxlCompose, FloatFramesKeepSourceAlphaAssociation) {
    auto decoder = lijxl::Decoder::open(premul).unwrap();
    ASSERT_TRUE(decoder.extra_channels()[0_usize].alpha_premultiplied);
    auto first = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(first.channels, 2_usize);
    EXPECT_TRUE((first.samples[0_usize] - f32(4.f / 255.f)).abs() < f32(1e-6f));
    EXPECT_TRUE((first.samples[1_usize] - f32(72.f / 255.f)).abs() < f32(1e-6f));
    auto second = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(second.pixels.bytes(), premul_pixels.subslice(6_usize, 6_usize));
}

TEST(JxlCompose, ReusesReferenceSlotsForAllBlendModesWithoutAlpha) {
    EXPECT_TRUE(matches_frames(modes, modes_pixels, usize(2)));
}

TEST(JxlCompose, OutputConversionDoesNotChangeSavedReferences) {
    auto source = lijxl::Decoder::open(modes).unwrap();
    auto target = lijxl::Decoder::open(modes).unwrap();
    ASSERT_TRUE(
        target.set_output_color({ .transfer_function = lijxl::TransferFunction::Linear }).is_ok());
    auto transform = licolor::ColorTransform::make(source.color_encoding().unwrap(),
                                                   target.color_encoding().unwrap())
                         .unwrap();
    for (usize n {}; n < 5_usize; ++n) {
        auto raw       = source.next_frame_f32().unwrap().unwrap();
        auto converted = target.next_frame_f32().unwrap().unwrap();
        ASSERT_EQ(converted.channels, 3_usize);
        for (usize i {}; i < raw.samples.len(); ++i) {
            const auto color = transform.apply({ raw.samples[i].as_cast<f64>(), f64(), f64() });
            for (usize c {}; c < 3_usize; ++c)
                EXPECT_EQ(converted.samples[i * 3_usize + c], color[c].as_cast<f32>());
        }
    }
    EXPECT_TRUE(target.next_frame_f32().unwrap().is_none());
}
