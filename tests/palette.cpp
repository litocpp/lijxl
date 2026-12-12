#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

// The streams use a zero MA predictor so that palette prediction is tested independently.
// Expected pixels were decoded by libjxl 0.12.0.
TEST(Jxl, CombinesDeltaAndAbsolutePaletteEntries) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x10\x80\x48\x08\x02\x01\x00\x64\x00\x4b\x20\x9c"
                             "\x03\xdc\xfd\xff\x5f\x20\x02\x02\x08\xd6\x08\x3a\x24\x0e\x1a\x01"
                             "\xa4\x1c\x2f\x61\x82\x00"_bytes;
    constexpr auto pixels  = "\x12\x28\x5a\x15\x27\x61\x15\x27\x61\x19\x2b\x65\x15\x27\x61\x20"
                             "\x27\x61\x15\x27\x61\x20\x20\x20\x00\x00\x00"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, UpdatesWeightedPalettePredictionOnAbsoluteEntries) {
    constexpr auto stream  = "\xff\x0a\x10\x00\x06\x80\x48\x08\x02\x01\x00\x78\x00\x4b\x20\x9c"
                             "\x03\xdc\xfd\xff\x5f\x20\x04\x02\x30\x26\x01\xdc\x97\xbb\x1e\x20"
                             "\x26\xd1\x1c\x22\x00\x94\x03\x06\x64\x20\x07"_bytes;
    constexpr auto pixels  = "\x80\x3d\xb4\x82\x35\xb6\x84\x2c\xb8\x88\x2f\xbc\x7e\x39\xb2\x86"
                             "\x30\xba\x3f\x50\x28\x59\x40\x55\x85\x31\xac\x5d\x3b\x62\x3f\x3b"
                             "\x28\x47\x34\x2f"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, ScalesAndWrapsImplicitDeltasAtSixteenBits) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x0a\xe0\x07\x12\x08\x02\x01\x00\x5c\x00\x4b\x20"
                             "\x9c\x03\xdc\xfd\xff\x5f\x20\x02\xa8\x07\xee\x0e\xe2\x1c\xa0\x07"
                             "\xca\xf1\x92\xfc\x00"_bytes;
    constexpr auto pixels  = "\x2e\xe0\x13\x88\x1f\x40\x32\xe0\x17\x88\x23\x40\x2e\xe0\x13\x88"
                             "\x1f\x40\x39\xe0\x13\x88\x1f\x40\x2e\xe0\x13\x88\x1f\x40\x2e\xe0"
                             "\x13\x88\x1f\x40"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, ExpandsImplicitOnlyPalette) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x0a\x80\x48\x08\x02\x01\x00\x48\x00\x4b\x20\x9c"
                             "\x03\xdc\xfd\xff\x5f\x20\x00\x08\xca\x41\x00\x12\x2f\xf5\x00"_bytes;
    constexpr auto pixels  = "\x04\x04\x04\x00\x00\x00\x20\x20\x20\x00\x00\x00\xff\xff\xff\x00"
                             "\x00\x00"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, InvertsNestedPaletteOnMetadataChannel) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x06\x80\x48\x08\x02\x01\x00\x68\x00\x4b\x20\x9c"
                             "\x03\xdc\xfd\xff\x2f\x04\x42\x00\x08\x00\x01\x20\x72\x37\x6d\x52"
                             "\x18\x58\xc2\x30\x04\x08\x10"_bytes;
    constexpr auto pixels  = "\x05\x37\x9b\xe1\x9b\x37\x05\x37\x9b\xe1\x9b\x37"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, RestoresMetadataBeforeReversingColorTransform) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x04\x80\x48\x08\x02\x01\x00\x90\x00\x4b\x20\x9c"
                             "\x03\xdc\xfd\xff\xef\x04\x40\x00\x08\x81\x00\x10\x03\x01\x00\x40"
                             "\x20\x04\x00\x87\xc2\x67\x3e\x01\x04\x21\x05\x02\x04\x08\x01\x00"
                             "\x02"_bytes;
    constexpr auto pixels  = "\x17\x94\x00\x00\x94\x00\x17\x94\x01"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, HandlesFullSignedRangeOfPaletteIndices) {
    constexpr auto stream =
        "\xff\x0a\x00\x00\x06\x80\x48\x08\x02\x01\x00\x8c\x00\x4b\x20\xac"
        "\x0f\xc0\xc1\xfd\xff\xff\xff\xff\xff\xff\xff\x5f\x20\x02\x08\xc2"
        "\x4f\xf8\x09\x3f\x10\xfc\xff\xff\xff\x03\xff\xff\xff\x3f\xf9\x01"_bytes;
    constexpr auto pixels  = "\x7f\x7f\x7f\x7f\x5f\x5f\x7f\x3f\xbf\x7f\x3f\xbf"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    EXPECT_EQ(decoded->pixels.bytes(), pixels);
}

TEST(Jxl, RejectsMixedPaletteChannelsAndInvalidPredictors) {
    constexpr auto mixed = "\xff\x0a\x00\x00\x00\x80\x48\x08\x02\x01\x00\x44\x00\x4b\x20\x9c"
                           "\x03\xdc\xfd\xff\x2f\x04\x22\x00\x08\x1c\x00\x08\x00\x00"_bytes;
    constexpr auto invalid_predictor =
        "\xff\x0a\x00\x00\x00\x80\x48\x08\x02\x01\x00\x2c\x00\x4b\x20\x9c"
        "\x03\xdc\xfd\xff\x5f\x20\x02\x70"_bytes;
    for (auto stream : { mixed, invalid_predictor }) {
        auto decoded = lijxl::decode(stream);
        ASSERT_TRUE(decoded.is_err());
        EXPECT_TRUE(decoded.unwrap_err().is_InvalidData());
    }
}

TEST(Jxl, SkipsUnusedLocalTreeForEmptyGlobalPalette) {
    constexpr auto stream  = "\xff\x0a\x00\x00\x00\x82\x48\x08\x02\x01\x00\x24\x00\x00\x00\x40"
                             "\x00\x04\x00\x4b\x20\xb0\x40\x00\x00\x12\x08\x00\x03\x03"_bytes;
    auto           decoded = lijxl::decode(stream);
    ASSERT_TRUE(decoded.is_ok());
    ASSERT_EQ(decoded->pixels.bytes().len(), usize(257 * 3));
    for (auto sample : decoded->pixels.bytes()) EXPECT_EQ(sample, u8(32));
}
