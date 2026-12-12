#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
// Two passes carry different resolutions. The final AC tile has no horizontal residual.
constexpr auto split = "\xff\x0a\x08\x00\x00\x82\xa0\xb8\x11\x08\x28\x02\x01\x00\x28\x00"
                       "\x00\x00\x40\x04\x44\x40\x00\x44\x40\x04\x00\x00\x4b\xe0\x2f\x50"
                       "\x00\x78\x16\x03\x04\x00\xf3\xff\xff\xff\xff\xff\xff\xff\xff\xff"
                       "\xff\xff\xff\xff\xff\xff\x0f\xf3\xff\xff\xff\xff\xff\xff\xff\xff"
                       "\xff\xff\xff\xff\xff\xff\xff\x0f\x33\x03\x00\x00\x00\x00\x00\x00"
                       "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x03\x00\x00\x00\x00\x00"
                       "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"_bytes;
} // namespace

TEST(JxlGroups, DecodesSeparateResolutionsInPassOrder) {
    auto decoded = lijxl::decode(split);
    ASSERT_TRUE(decoded.is_ok());
    auto bytes = decoded->pixels.bytes();
    ASSERT_EQ(bytes.len(), usize(514));
    for (usize i {}; i < bytes.len(); ++i) EXPECT_EQ(bytes[i], u8(i < usize(257) ? 24 : 8));
}

TEST(JxlGroups, RejectsPassIndicesOutsideTheFrameAndShortSections) {
    Vec<u8> bad;
    bad.extend_from_slice(split);
    bad[usize(11)] = u8(18);
    EXPECT_TRUE(lijxl::decode(bad.as_slice()).unwrap_err().is_InvalidData());
    auto short_section = split.subslice(usize(), split.len() - usize(1));
    EXPECT_TRUE(lijxl::decode(short_section).unwrap_err().is_UnexpectedEof());
}

TEST(JxlGroups, SingleTileWithMultiplePassesOrExplicitDcWeights) {
    constexpr auto passes  = "\xff\x0a\x08\x00\x04\x80\x48\x08\x28\x02\x01\x00\x24\x00\x00\x00"
                             "\x00\x00\x00\x00\x4b\xe0\xbf\x7f\x01\xf8\xcf\x03\x7a"_bytes;
    constexpr auto weights = "\xff\x0a\x08\x00\x04\x80\x48\x08\x00\x01\x00\x3c\x00\x00\x78\x00"
                             "\x80\x00\x84\x4a\xe0\xbf\x7f\x01\xf8\xcf\x03\x7a"_bytes;
    constexpr auto pixels  = "\x7f\x00\x00\x7f\x00\x7f\x7f\x00\x7f\x7f\x00\x7f\x00\x00\x7f\x00"
                             "\x7f\x00"_bytes;
    for (auto input : { passes, weights }) {
        auto decoded = lijxl::decode(input);
        ASSERT_TRUE(decoded.is_ok());
        EXPECT_EQ(decoded->pixels.bytes(), pixels);
    }
}

TEST(JxlGroups, AssemblesTwoDcGroupsWithinTheWorkspaceLimit) {
    constexpr auto stream  = "\xff\x0a\x00\x86\x48\x08\x08\x8a\x1b\x01\x08\x00\x01\x00\x88\x40"
                             "\x01\x14\x00\x00\x14\x40\x01\x14\x40\x01\x14\x40\x01\x14\x40\x01"
                             "\x14\x40\x01\x14\x40\x01\x14\x40\x01\x14\x40\x01\x14\x40\x01\x4b"
                             "\x18\x13\xcf\x82\x03\x80\x49\x60\x5c\xfd\xff\xad\x39\x01\x0e\x15"
                             "\x00\x50\xa6\x13\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                             "\x00\xd3\x10\x84\x02\x00\x03\x0d\x39\x01\x00\x63\xe8\x50\x39\x00"
                             "\x63\xe8\x50\x39\x00\x63\xe8\x50\x39\x00\x63\xe8\x50\x39\x00\x63"
                             "\xe8\x50\x39\x00\x63\xe8\x50\x39\x00\x63\xe8\x50\x39\x00\x63\xe8"
                             "\x50\x39\x00\x83\x08\xa2\x03\x00\xd3\x97\x7b\x08\x00\xd3\x97\x7b"
                             "\x08\x00\xd3\x97\x7b\x08\x00\xd3\x97\x7b\x08\x00\xd3\x97\x7b\x08"
                             "\x00\xd3\x97\x7b\x08\x00\xd3\x97\x7b\x08\x00\xd3\x97\x7b\x08\x00"
                             "\x43\xf6\x17\x02\x00"_bytes;
    auto           limited = lijxl::decode(stream, { .max_working_bytes = usize(64 * 1024) });
    EXPECT_TRUE(limited.unwrap_err().is_LimitExceeded());
    auto decoded = lijxl::decode(stream, { .max_working_bytes = usize(2 * 1024 * 1024) });
    ASSERT_TRUE(decoded.is_ok());
    const auto bytes = decoded->pixels.bytes();
    ASSERT_EQ(bytes.len(), usize(1061 * 193));
    for (auto sample : bytes) ASSERT_EQ(sample, u8(49));
}

// Reference colors use libjxl float output rounded to the nearest integer without dithering.
TEST(JxlFilter, UsesDefaultKernelAndPreservesAlphaWithCustomWeights) {
    constexpr auto defaults = "\xff\x0a\x08\x00\x04\x80\x48\x08\x00\x09\x24\x00\x4b\xe0\xbf\x7f"
                              "\x01\xf8\xcf\x03\x7a"_bytes;
    constexpr auto rgb      = "\x7a\x00\x1f\x72\x05\x6d\x6d\x0d\x72\x72\x00\x72\x1f\x0d\x6d\x12"
                              "\x60\x1f"_bytes;
    auto           first    = lijxl::decode(defaults);
    ASSERT_TRUE(first.is_ok());
    EXPECT_EQ(first->pixels.bytes(), rgb);
    constexpr auto custom = "\xff\x0a\x10\x00\x08\x80\x95\x08\x00\x10\x03\xd0\x98\xa9\x28\xbc"
                            "\x7c\x94\x00\xd0\x00\xc0\x1c\x50\x09\x20\x08\x30\x69\xe6\xa6\x19"
                            "\x67\x33\x0f\x30\x51\xb3\x0e\x40\x13\x00\x3c\x00\x4b\xe0\xbf\x7f"
                            "\x01\xf8\xcf\x09\x18\xf2\xe3\x06\x0c\xd8\x01"_bytes;
    constexpr auto rgba   = "\x7b\x00\x2f\x7f\x6c\x03\x63\x00\x5d\x09\x6a\x00\x11\x17\x53\x00"
                            "\x03\x74\x14\x00\x57\x0d\x53\x00\x23\x1b\x50\x00\x15\x66\x21\x00"
                            "\x14\x6b\x1d\x7f\x12\x6f\x19\x7f\x0b\x73\x17\x00\x0b\x73\x14\x7f"
                            "\x10\x72\x0b\x7f\x59\x17\x13\x7f\x6b\x0d\x53\x00"_bytes;
    auto           second = lijxl::decode(custom);
    ASSERT_TRUE(second.is_ok());
    EXPECT_EQ(second->pixels.bytes(), rgba);
}

TEST(JxlFilter, MirrorsSingleRowAtBothEdges) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x14\x80\xa0\xb8\x11\x08\x00\x31\x00\x8d\x99\x8a"
                             "\xc2\xcb\x47\x09\x00\x0d\x00\x8c\x01\x95\x00\x82\x00\x93\x66\x6e"
                             "\x9a\x71\x36\xf3\x00\x13\x35\xeb\x00\x34\x01\x24\x00\x4b\xe0\xbf"
                             "\x7f\x01\xf8\xcf\xe1\x00"_bytes;
    constexpr auto gray    = "\x7f\x7e\x6c\x13\x01\x01\x13\x6c\x7d\x6c\x14"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), gray);
}

TEST(JxlFilter, RejectsInvalidDcWeightsAndFilterParameters) {
    constexpr auto zero_dc    = "\xff\x0a\x08\x00\x04\x80\x48\x08\x00\x01\x00\x3c\x00\x00\x00\x00"
                                "\x80\x00\x84\x4a\xe0\xbf\x7f\x01\xf8\xcf\x03\x7a"_bytes;
    constexpr auto zero_sigma = "\xff\x0a\x08\x00\x04\x80\x48\x08\x00\x21\x00\x00\x00\x24\x00\x4b"
                                "\xe0\xbf\x7f\x01\xf8\xcf\x03\x7a"_bytes;
    constexpr auto nan_sigma  = "\xff\x0a\x08\x00\x04\x80\x48\x08\x00\x41\x00\xfc\x00\x24\x00\x4b"
                                "\xe0\xbf\x7f\x01\xf8\xcf\x03\x7a"_bytes;
    for (auto input : { zero_dc, zero_sigma, nan_sigma })
        EXPECT_TRUE(lijxl::decode(input).unwrap_err().is_InvalidData());
}

TEST(JxlGroups, ResumesModularAfterAnIntermediatePass) {
    using Kind   = lijxl::EventKind;
    auto decoder = lijxl::Decoder::stream().unwrap();
    decoder.feed(split.subslice(0_usize, split.len() - 1_usize)).unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    auto partial = decoder.process().unwrap();
    ASSERT_TRUE(partial.kind == Kind::Progression);
    EXPECT_EQ(partial.completed_passes, 1u);
    EXPECT_EQ(partial.total_passes, 2u);
    EXPECT_EQ(partial.frame->pixels.width(), 257_u32);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::NeedInput);
    decoder.feed(split.subslice(split.len() - 1_usize, 1_usize)).unwrap();
    decoder.close_input().unwrap();
    auto final = decoder.process().unwrap();
    ASSERT_TRUE(final.kind == Kind::Frame);
    auto expected = lijxl::decode(split).unwrap();
    EXPECT_EQ(final.frame->pixels.bytes(), expected.pixels.bytes());
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
}
