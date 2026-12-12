#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
// Reference samples use libjxl 0.11.2 float output rounded to the nearest even integer.
void check_edges(slice<u8> stream, usize size, slice<u8> first, slice<u8> last) {
    auto result = lijxl::decode(stream);
    ASSERT_TRUE(result.is_ok());
    const auto bytes = result->pixels.bytes();
    ASSERT_EQ(bytes.len(), size);
    EXPECT_EQ(bytes.subslice(usize(), first.len()), first);
    EXPECT_EQ(bytes.subslice(size - last.len(), last.len()), last);
}
constexpr auto progressive = "\xff\x0a\x30\x00\x14\x0c\x0a\x02\x00\x00\x80\x00\x00\x30\x00\x50"
                             "\x00\x50\x4a\x28\x34\x14\x9e\x05\xb2\x03\x09\x40\x23\xc7\x4d\x80"
                             "\x89\x9c\x26\x90\x44\xf6\xfd\x64\xad\xcb\x84\x24\xe0\xc3\x04\xa2"
                             "\x00\x00\x50\x01\xb5\x9f\x20\x00\x00\x15\x2a\xa3\x8c\x1b\xbc\x9c"
                             "\xeb\xf9\xf2\x43\x87\xc5\xb4\x8d\xeb\x0c\x6d\xb5\x6d\x61\x49\x22"
                             "\x94\x42\x12\x29\x13\xb0\x7c\x7c\x84\x4a\x12\x49\x11\x1c\xdc\xfe"
                             "\xdf\x15\x89\x48\xc9\xf6\xdb\x3a\x7d\xd3\x0a\x4c\x02\x20\xe7\xe9"
                             "\xec\x09\x80\xa8\xfd\x52\x1c\x9f\xaf\x4b\xde\xb4\xac\x48\x3a\x01"
                             "\x90\xf3\xa6\xca\x82\x80\x88\x02"_bytes;
} // namespace

TEST(JxlVarDct, RestoresDefaultFrameAndSpecialTransforms) {
    constexpr auto defaults = "\xff\x0a\x38\x00\x0e\x0c\x01\x50\x00\xf9\x1f\x97\x40\x38\x07\xb8"
                              "\xfb\xff\x67\x9c\x05\x18\x00\x08\x3f\x54\xfe\x71\x38"_bytes;
    check_edges(defaults,
                usize(192),
                "\xd9\x00\xff\xb3\x61\xea\x88\x77\x81\x7c\x78\x7b"_bytes,
                "\x73\x78\x7b\x6a\x7a\x62\x74\x78\x7a\x86\x71\xad"_bytes);
    constexpr auto afv = "\xff\x0a\x38\x00\x0e\x0c\x00\x12\x08\x00\x54\x00\xf9\x1f\x97\x40"
                         "\x38\x07\xb8\xfb\xff\x67\x9c\x05\x18\x00\xe5\xf0\x43\xe5\x1f\x87"
                         "\x03"_bytes;
    check_edges(afv,
                usize(192),
                "\xaa\x61\xcc\x92\x70\x97\xa0\x6f\xaa\xa0\x6f\xa9"_bytes,
                "\x51\x80\x6f\x75\x79\x76\x75\x79\x76\x65\x7d\x72"_bytes);
    constexpr auto tall = "\xff\x0a\x78\x00\x0e\x0c\x00\x12\x08\x00\x5c\x00\xf9\x1f\x97\x40"
                          "\x38\x07\xb8\xfb\xff\x67\x9c\x75\x17\x00\xc0\x00\x08\xc3\x0f\x50"
                          "\xf9\xc7\xe1"_bytes;
    check_edges(tall,
                usize(384),
                "\xd7\x00\xff\xbe\x45\xfb\x9b\x69\xb5\x81\x75\x86"_bytes,
                "\x80\x7a\x7f\x86\x78\x88\x82\x79\x84\x7a\x7c\x7b"_bytes);
    constexpr auto wide = "\xff\x0a\x38\x00\x1e\x0c\x00\x12\x08\x00\x5c\x00\xf9\x1f\x97\x40"
                          "\x38\x07\xb8\xfb\xff\x67\x9c\x75\x17\x00\xc0\x00\x88\xc3\x0f\x50"
                          "\xf9\xc7\xe1"_bytes;
    check_edges(wide,
                usize(384),
                "\xd7\x00\xff\xbc\x49\xf5\x96\x6c\xa9\x7b\x78\x79"_bytes,
                "\x78\x7c\x78\x74\x7d\x74\x75\x7d\x76\x7a\x7c\x7b"_bytes);
}

TEST(JxlVarDct, DecodesCustomAndRawQuantizationTables) {
    constexpr auto band = "\xff\x0a\x38\x00\x0e\x0c\x00\x12\x08\x00\x84\x00\xf9\x1f\x97\x40"
                          "\x38\x07\xb8\xfb\xff\x67\x9c\x05\x18\x00\x08\x3f\x30\xcc\x39\x99"
                          "\x24\x4d\x3d\x01\x00\x00\x00\x00\x00\x28\xff\x38\x1c"_bytes;
    check_edges(band,
                usize(192),
                "\xff\x00\x37\xec\x35\x62\x97\x70\x75\x80\x77\x78"_bytes,
                "\x6e\x7b\x79\x55\x7f\x7b\x70\x7a\x79\x9c\x6e\x74"_bytes);
    constexpr auto raw = "\xff\x0a\x38\x00\x0e\x0c\x00\x12\x08\x00\x84\x00\xf9\x1f\x97\x40"
                         "\x38\x07\xb8\xfb\xff\x67\x9c\x05\x18\x00\x08\x3f\x38\x00\x84\x48"
                         "\xe0\x0f\x21\x00\x00\x00\x00\x00\x80\xf2\x8f\xc3\x01"_bytes;
    check_edges(raw,
                usize(192),
                "\xff\x00\x43\xcf\x41\x62\x90\x70\x74\x7e\x77\x77"_bytes,
                "\x71\x7b\x7a\x5e\x7f\x7c\x72\x7a\x79\x93\x6e\x73"_bytes);
}

TEST(JxlVarDct, RejectsInvalidCoefficientCountsAndQuantization) {
    constexpr auto count       = "\xff\x0a\x38\x00\x0e\x0c\x00\x12\x08\x00\x54\x00\xf9\x1f\x97\x40"
                                 "\x38\x07\xb8\xfb\xff\x67\x9c\x05\x18\x00\x08\x3f\x54\x7e\x03\x02"
                                 "\x08"_bytes;
    constexpr auto mode        = "\xff\x0a\x78\x00\x1e\x0c\x00\x12\x08\x00\xd4\x00\xf9\x1f\x97\x40"
                                 "\x38\x07\xb8\xfb\xff\x67\x9c\x75\xd7\x61\x97\x01\x00\x00\x00\x18"
                                 "\x00\x41\xf8\x01\x00\x00\x40\x00\x97\x80\x99\x00\x9b\x00\x97\x80"
                                 "\x99\x00\x9b\x00\x97\x80\x99\x00\x9b\x00\x00\x00\x00\x40\xf9\xc7"
                                 "\xe1"_bytes;
    constexpr auto denominator = "\xff\x0a\x38\x00\x0e\x0c\x00\x12\x08\x00\x68\x03\xf9\x1f\x97\x40"
                                 "\x38\x07\xb8\xfb\xff\x67\x9c\x05\x18\x00\x08\x3f\x38\x00\xc0\x10"
                                 "\x86\x15\x88\x08\xc3\x0a\x44\x84\x61\x05\x22\xc2\xb0\x02\x11\x61"
                                 "\x58\x81\x88\x30\xac\x40\x44\x18\x56\x20\x22\x0c\x2b\x10\x11\x86"
                                 "\x15\x88\x08\xc3\x0a\x44\x84\x61\x05\x22\xc2\xb0\x02\x11\x61\x58"
                                 "\x81\x48\x49\xdd\x90\x49\x91\x92\xba\x21\x93\x22\x25\x75\x43\x26"
                                 "\x45\x4a\xea\x86\x4c\x8a\x94\xd4\x0d\x99\x14\x29\xa9\x1b\x32\x29"
                                 "\x52\x52\x37\x64\x52\xa4\xa4\x6e\xc8\xa4\x48\x49\xdd\x90\x49\x91"
                                 "\x92\xba\x21\x93\x22\x25\x75\x43\x26\x45\x4a\xea\x86\x4c\x8a\x94"
                                 "\xd4\x0d\x29\x19\x32\xee\x90\x93\x4a\x86\x8c\x3b\xe4\xa4\x92\x21"
                                 "\xe3\x0e\x39\xa9\x64\xc8\xb8\x43\x4e\x2a\x19\x32\xee\x90\x93\x4a"
                                 "\x86\x8c\x3b\xe4\xa4\x92\x21\xe3\x0e\x39\xa9\x64\xc8\xb8\x43\x4e"
                                 "\x2a\x19\x32\xee\x90\x93\x4a\x86\x8c\x3b\xe4\xa4\x92\x21\xe3\x0e"
                                 "\x39\xa9\x64\xc8\xb8\x43\x4e\x2a\x19\x32\xee\x10\x00\x00\x00\x00"
                                 "\x00\x80\xf2\x8f\xc3\x01"_bytes;
    for (auto stream : { count, mode, denominator })
        EXPECT_TRUE(lijxl::decode(stream).unwrap_err().is_InvalidData());
}

TEST(JxlVarDct, CombinesScansBeforeReconstruction) {
    constexpr auto scans = "\xff\x0a\x10\xd0\x01\x00\x93\x82\x11\xa2\x00\x00\x9c\x00\x02\x7c"
                           "\x80\x01\x24\x00\x04\xb5\x9f\x20\x00\x00\x15\x2a\xa3\x8c\x1b\xbc"
                           "\x9c\xeb\xf9\xf2\x43\x87\xc5\xb4\x8d\xeb\x0c\x6d\xb5\x6d\x61\x09"
                           "\x63\xb3\xbd\x30\x48\x48\x38\x83\x8d\x0b\xfd\x18\xcd\xb9\xeb\x77"
                           "\xc3\x66\x02\x00\x95\x24\xd2\x81\xee\x76\x8b\x00\x3c\x48\x49\x22"
                           "\x19\xa2\x67\xba\xa9\x01\x38\x5c\x49\x22\x0d\x21\x37\xba\xad\x54"
                           "\xd4\x83\x07\x7e\x1b\xeb\xd1\x31\x0c\xa5\xfe\x34\x48\x39\x0f\x1b"
                           "\x24\x0c\x17\xfc\x33\xcb\xf8\x24\x04\x38\x0b\xe8\x06\x8f\x96\xac"
                           "\x42\x00"_bytes;
    auto           image = lijxl::decode(scans).unwrap();
    EXPECT_EQ(image.pixels.bytes(),
              "\x22\x25\xab\x3f\x24\xa7\x60\x26\xa1\x85\x21\x97\xa8\x1d\x8c\x00"
              "\x74\xb7\x32\x73\xb2\x5d\x74\xa9\x87\x73\x9d\xab\x76\x8f\x00\xc8"
              "\xbc\x38\xc5\xb5\x64\xc4\xaa\x92\xc2\x99\xb9\xc5\x86"_bytes);
}

TEST(JxlVarDct, UsesLowerResolutionFrameBeforeColorConversion) {
    check_edges(progressive,
                usize(231),
                "\x00\xef\xcf\x00\xf0\xca\x00\xf1\xc1\x19\xf2\xb3\x48\xf2\xa0"_bytes,
                "\x78\x03\x81\x88\x01\x76\xa0\x00\x64\xb4\x00\x5a\xc4\x03\x52"_bytes);
    auto reader = lijxl::Decoder::open_reader(rstd::io::Cursor(progressive)).unwrap();
    EXPECT_EQ(reader.info().width, u32(11));
    EXPECT_EQ(reader.info().height, u32(7));
    auto image = rstd::move(reader).decode().unwrap();
    EXPECT_EQ(image.pixels.width(), u32(11));
    EXPECT_EQ(image.pixels.height(), u32(7));
}
TEST(JxlVarDct, RejectsMissingLowFrequencyFrameAndTruncation) {
    Vec<u8> missing;
    missing.extend_from_slice(progressive.subslice(usize(), usize(6)));
    missing.extend_from_slice(progressive.subslice(usize(44), progressive.len() - usize(44)));
    EXPECT_TRUE(lijxl::decode(missing.as_slice()).unwrap_err().is_InvalidData());
    for (usize n {}; n < progressive.len(); ++n)
        ASSERT_TRUE(lijxl::decode(progressive.subslice(usize(), n)).is_err());
    EXPECT_TRUE(lijxl::decode(progressive, { .max_working_bytes = usize(1024) })
                    .unwrap_err()
                    .is_LimitExceeded());
}
TEST(JxlVarDct, CrossesDcGroupBoundaries) {
    constexpr auto stream = "\xff\x0a\x00\x80\x04\x10\x48\x8a\x1b\x01\x00\x13\x88\x02\x94\xe3"
                            "\x93\x06\xc2\x24\x34\xe0\xc0\x09\x04\x40\x00\x04\x40\x00\x04\x40"
                            "\x00\x04\x40\x00\x58\x40\x00\x78\x00\xb5\x9f\x20\x00\x00\x15\x2a"
                            "\xa3\x8c\x1b\xbc\x9c\xeb\xf9\xf2\x43\x87\xc5\xb4\x8d\xeb\x0c\x6d"
                            "\xb5\x6d\x21\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                            "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                            "\x00\x89\x24\x91\x20\x81\x81\x43\x10\xc4\x24\xb6\x41\xff\x29\x44"
                            "\x31\x38\xa9\x3f\x91\x24\x42\x29\x98\x04\x8e\x19\x63\x70\x66\x8c"
                            "\x31\x93\x2c\xa3\x05\xa0\x03\x01\x00\x00\x00\x00\x00\x00\x00\x00"
                            "\x89\x24\x51\x2c\x58\x48\x62\x85\x02\xc2\x14\x22\x49\x84\x52\x48"
                            "\x22\x45\x02\x12\x69\x00\x01\x43\xa0\x08\xfe\x77\x38\x9b\x1e\xc0"
                            "\x82\x95\xd8\x0f\xb5\xa0\xd9\xf0\xfb\x36\x09\x12\x24\xde\x9f\x01"
                            "\x38\x00\x00\xd4\x00"_bytes;
    auto           image  = lijxl::decode(stream).unwrap();
    ASSERT_EQ(image.pixels.bytes().len(), usize(2051));
    for (auto pixel : image.pixels.bytes()) ASSERT_EQ(pixel, u8(37));
}

TEST(JxlVarDct, PreservesAlphaAlongsideXyb) {
    constexpr auto rgba  = "\xff\x0a\x08\x40\xb0\x13\x00\x4c\x80\x28\x00\xf8\x00\xb5\x9f\x20"
                           "\x00\x00\x15\x2a\xa3\x8c\x1b\xbc\x9c\xeb\xf9\xf2\x43\x87\xc5\xb4"
                           "\x8d\xeb\x0c\x6d\xb5\x6d\x61\x09\x63\xb3\x3d\x17\x0a\x06\x09\x49"
                           "\x71\x71\x70\x93\x31\xd6\x09\x86\xa8\x8f\x84\xe8\x08\xe3\x32\xc6"
                           "\xcd\xab\xc7\xee\x64\xe9\xa9\x4a\x12\xa1\x2c"_bytes;
    auto           image = lijxl::decode(rgba).unwrap();
    EXPECT_EQ(image.pixels.bytes(),
              "\x30\x5f\xba\x00\x30\x5f\xba\x3c\x30\x5f\xba\x78\x30\x5f\xba\x78"
              "\x30\x5f\xba\xb4\x30\x5f\xba\xf0"_bytes);
}

TEST(JxlVarDct, ReconstructsRgbWithoutOpsin) {
    constexpr auto rgb   = "\xff\x0a\x08\x70\x10\x09\x00\x40\x14\x00\x2c\x01\xb5\x9f\x20\x00"
                           "\x00\x15\x2a\xa3\x8c\x1b\xbc\x9c\xeb\xf9\xf2\x43\x87\xc5\xb4\x8d"
                           "\xeb\x0c\x6d\xb5\x6d\x61\x09\x63\xb3\xbd\x30\x48\x48\x38\x85\x8d"
                           "\x0b\xe2\xed\x66\x20\x9d\x21\x8a\x30\x24\x84\x48\x25\x89\xc4\x44"
                           "\xde\xae\x58\x6f\x06\x08\x44\x19\x4c\x03\x3a\x00\xa8\x75\xfc\xf8"
                           "\x1a\xdc\x01\xd8\x05\x00\x02"_bytes;
    auto           image = lijxl::decode(rgb).unwrap();
    EXPECT_EQ(image.pixels.bytes(),
              "\x25\x6e\xac\x2b\x6e\xac\x32\x6e\xac\x38\x6e\xac\x25\x7e\xad\x2b"
              "\x7e\xad\x32\x7e\xad\x38\x7e\xad"_bytes);
}

TEST(JxlVarDct, UsesModularXybWeights) {
    constexpr auto xyb   = "\xff\x0a\x08\xc0\x01\x08\x82\x00\x00\x8c\x00\x00\x30\x00\x50\x00"
                           "\x50\x4a\x38\x41\xe6\xad\xdc\x29\x52\xa8\x87\x39\x20\x93\x41\x26"
                           "\x83\x9a\x8c\x84\x42\x42\x3c\xd9\x7b\xef\xbd\x49\x00\x00"_bytes;
    auto           image = lijxl::decode(xyb).unwrap();
    EXPECT_EQ(image.pixels.bytes(),
              "\x41\x41\xed\x41\x41\xed\x41\x41\xed\x41\x41\xed\x41\x41\xed\x41"
              "\x41\xed"_bytes);
}

TEST(JxlVarDct, ReportsAndAppliesBt709) {
    constexpr auto stream = "\xff\x0a\x00\x10\x90\x50\x8a\x00\x13\x88\x02\x00\xc4\x00\xb5\x9f"
                            "\x20\x00\x00\x15\x2a\xa3\x8c\x1b\xbc\x9c\xeb\xf9\xf2\x43\x87\xc5"
                            "\xb4\x8d\xeb\x0c\x6d\xb5\x6d\x61\x09\x63\xb3\xbd\x30\x48\x48\x38"
                            "\x83\x8d\x8b\xec\xb9\x39\x0c\xfd\xc6\x1b\x90\x10\x95\x24\x00"_bytes;
    auto           image  = lijxl::decode(stream).unwrap();
    EXPECT_TRUE(image.header.transfer_function == lijxl::TransferFunction::Bt709);
    auto curve = image.header.transfer_curve().unwrap();
    EXPECT_TRUE((curve.encode(f64(.01)) - f64(.045)).abs() < f64(1e-10));
    EXPECT_EQ(curve.encode(f64(-.125)), f64(-.5625));
    EXPECT_EQ(curve.decode(f64(-.5625)), f64(-.125));
    EXPECT_EQ(image.pixels.bytes(), "\x31\x64\xb4"_bytes);
}

TEST(JxlVarDct, DeliversDcPyramidBeforeTheMainFrame) {
    using Kind   = lijxl::EventKind;
    auto decoder = lijxl::Decoder::stream().unwrap();
    decoder.feed(progressive.subslice(0_usize, 44_usize)).unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    auto dc = decoder.process().unwrap();
    ASSERT_TRUE(dc.kind == Kind::Progression);
    EXPECT_EQ(dc.dc_level, 1u);
    EXPECT_EQ(dc.frame->pixels.width(), 2_u32);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::NeedInput);
    decoder.feed(progressive.subslice(44_usize, progressive.len() - 44_usize)).unwrap();
    decoder.close_input().unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    auto expected = lijxl::decode(progressive).unwrap();
    for (;;) {
        auto event = decoder.process().unwrap();
        if (event.kind == Kind::Progression) continue;
        ASSERT_TRUE(event.kind == Kind::Frame);
        EXPECT_EQ(event.frame->pixels.bytes(), expected.pixels.bytes());
        break;
    }
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
}

TEST(JxlVarDct, AccumulatesSpectralPassesWithoutReplayingEarlierGroups) {
    using Kind = lijxl::EventKind;
    // libjxl 0.13.0, progressive AC, 8x8 RGB.
    constexpr auto input    = "\xff\x0a\x41\x06\x00\x95\x82\x11\xa2\x00\x00\x40\xc0\x01\x70\x00"
                              "\x01\x18\x00\x0f\x15\x85\xe2\x25\x8c\xcd\xf6\xc2\x20\x21\xe1\x0c"
                              "\x36\x2e\xca\x30\xcd\xa9\x90\x38\x6c\xa0\x00\x95\x24\x4a\x70\x63"
                              "\xb8\x95\x24\x12\x20\xee\xf6\x5e\x00\xa4\x90\x02\x29\x70\x50\x55"
                              "\xc5\x18\x15\x19\xa3\xa2\x00\xf3\xd4\x40\x00\x0b\xf5\x1d\x52\x58"
                              "\x13\xf8\x4f\xe5\x0b\xa6\x22\xb3\x4f\xd9\x8f\x6b\x37\x98\xc2\x97"
                              "\xdc\x50\x7a\xf2\x90\x74\x57\x3f\xf6\x78\x42\x01\x30\x1a\x21\xa5"
                              "\x2e\x7f\x49\x06\x53\x38\xa2\x51\xb5\xda\x9a\xc2\x3c\xcd\xc8\xbf"
                              "\x0a\xaa\x97\xac\x55\xaf\xf7\xa2\x93\x3c\x00\x92\x0c"_bytes;
    auto           expected = lijxl::decode(input).unwrap();
    auto           decoder  = lijxl::Decoder::stream().unwrap();
    usize          offset {};
    unsigned       passes {};
    for (;;) {
        auto event = decoder.process().unwrap();
        if (event.kind == Kind::NeedInput) {
            if (offset == input.len())
                decoder.close_input().unwrap();
            else
                decoder.feed(input.subslice(offset++, 1_usize)).unwrap();
        } else if (event.kind == Kind::Done)
            break;
        else if (event.kind == Kind::Progression || event.kind == Kind::Frame) {
            EXPECT_EQ(event.completed_passes, passes);
            EXPECT_EQ(event.total_passes, 3u);
            if (event.kind == Kind::Progression)
                EXPECT_TRUE(offset < input.len());
            else
                EXPECT_EQ(event.frame->pixels.bytes(), expected.pixels.bytes());
            constexpr array<u8, 4> first { 133_u8, 107_u8, 68_u8, 22_u8 };
            ASSERT_TRUE(passes < 4);
            EXPECT_EQ(event.frame->pixels.bytes()[0_usize], first[usize(passes)]);
            ++passes;
        }
    }
    EXPECT_EQ(passes, 4u);
    decoder.rewind().unwrap();
    decoder.set_output({ .detail = lijxl::ProgressiveDetail::Dc }).unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    auto dc = decoder.process().unwrap();
    ASSERT_TRUE(dc.kind == Kind::Progression);
    EXPECT_EQ(dc.completed_passes, 0u);
    auto final = decoder.process().unwrap();
    ASSERT_TRUE(final.kind == Kind::Frame);
    EXPECT_EQ(final.completed_passes, 3u);
    EXPECT_EQ(final.frame->pixels.bytes(), expected.pixels.bytes());
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
}

TEST(JxlVarDct, CanSkipIntermediateOutputsAndRewindAfterProgression) {
    auto decoder = lijxl::Decoder::open(progressive).unwrap();
    using Kind   = lijxl::EventKind;
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Progression);
    decoder.rewind().unwrap();
    decoder.set_output({ .detail = lijxl::ProgressiveDetail::Frames }).unwrap();
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::BasicInfo);
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::FrameHeader);
    auto final = decoder.process().unwrap();
    ASSERT_TRUE(final.kind == Kind::Frame);
    auto expected = lijxl::decode(progressive).unwrap();
    EXPECT_EQ(final.frame->pixels.bytes(), expected.pixels.bytes());
    EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
}
