#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
using Format  = licolor::PixelFormat;
using Mode    = lijxl::ProgressiveMode;
using Options = lijxl::VarDctOptions;
using Kind    = lijxl::EventKind;

auto pattern() -> licolor::PixelBuffer {
    auto image = licolor::PixelBuffer::make(259_u32, 39_u32, Format::Rgb8, 30303_usize).unwrap();
    auto bytes = image.view_mut().bytes;
    for (unsigned y = 0; y < 39; ++y)
        for (unsigned x = 0; x < 259; ++x) {
            const auto p       = usize((y * 259 + x) * 3);
            bytes[p]           = u8((x + 2 * y) % 256);
            bytes[p + 1_usize] = u8((2 * x + 3 * y) % 256);
            bytes[p + 2_usize] = u8((x + y + (x > 128 ? (x * y % 43) : 0)) % 256);
        }
    return image;
}

auto error(slice<u8> a, slice<u8> b) -> rstd::uint64_t {
    rstd::uint64_t sum = 0;
    for (usize i {}; i < a.len(); ++i) {
        const int d = int(a[i].to_primitive()) - int(b[i].to_primitive());
        sum += d * d;
    }
    return sum;
}
auto compress(licolor::PixelView image, Options settings) -> lijxl::EncodedImage {
    return lijxl::encode(image, { .vardct = Some(settings) }).unwrap();
}
} // namespace

TEST(JxlVarDctEncoder, MapsQualityAndPreservesLosslessEndpoints) {
    const auto image = pattern();
    auto       exact = lijxl::encode(image.view()).unwrap();
    auto       q100  = compress(image.view(), { .quality = Some(f32(100)) });
    auto       d0    = compress(image.view(), { .distance = Some(f32()) });
    EXPECT_EQ(exact.as_slice(), q100.as_slice());
    EXPECT_EQ(exact.as_slice(), d0.as_slice());
    EXPECT_EQ(lijxl::distance_from_quality(f32()).unwrap(), f32(25));
    EXPECT_TRUE((lijxl::distance_from_quality(f32(90)).unwrap() - f32(1)).abs() < f32(.00001f));
    EXPECT_TRUE((lijxl::distance_from_quality(f32(10)).unwrap() - f32(15.266667f)).abs() <
                f32(.00001f));
    auto low  = compress(image.view(), { .quality = Some(f32(35)) });
    auto high = compress(image.view(), { .quality = Some(f32(95)) });
    auto a    = lijxl::decode(low.as_slice()).unwrap();
    auto b    = lijxl::decode(high.as_slice()).unwrap();
    EXPECT_TRUE(low.len() < high.len());
    EXPECT_TRUE(error(image.bytes(), b.pixels.bytes()) < error(image.bytes(), a.pixels.bytes()));
    EXPECT_TRUE(error(image.bytes(), b.pixels.bytes()) < image.bytes().len().to_primitive() * 16);
}

TEST(JxlVarDctEncoder, DeliversProgressBeforeEndAndReconstructsIdenticalCoefficients) {
    const auto input    = pattern();
    auto       single   = compress(input.view(), {});
    auto       expected = lijxl::decode(single.as_slice()).unwrap();
    for (auto mode : { Mode::Spectral, Mode::Quantized }) {
        const auto     passes  = mode == Mode::Spectral ? 3u : 2u;
        auto           data    = compress(input.view(), { .progressive = mode });
        auto           decoder = lijxl::Decoder::stream().unwrap();
        usize          offset {};
        unsigned       received    = 0;
        rstd::uint64_t first_error = 0;
        for (;;) {
            auto event = decoder.process().unwrap();
            if (event.kind == Kind::NeedInput) {
                if (offset == data.len())
                    decoder.close_input().unwrap();
                else {
                    const auto n = rstd::min(17_usize, data.len() - offset);
                    decoder.feed(data.as_slice().subslice(offset, n)).unwrap();
                    offset += n;
                }
            } else if (event.kind == Kind::Done)
                break;
            else if (event.kind == Kind::Progression || event.kind == Kind::Frame) {
                EXPECT_EQ(event.total_passes, passes);
                EXPECT_EQ(event.completed_passes, received);
                const auto pixels = event.frame->pixels.bytes();
                if (! received) first_error = error(input.bytes(), pixels);
                if (event.kind == Kind::Progression)
                    EXPECT_TRUE(offset < data.len());
                else {
                    EXPECT_EQ(pixels, expected.pixels.bytes());
                    EXPECT_TRUE(error(input.bytes(), pixels) < first_error);
                }
                ++received;
            }
        }
        EXPECT_EQ(received, passes + 1);
    }
}

TEST(JxlVarDctEncoder, LimitsCompleteContainerAndRejectsUnreachableSizes) {
    const auto                 image    = pattern();
    auto                       baseline = compress(image.view(), { .distance = Some(f32(2)) });
    const auto                 cap      = baseline.len();
    const lijxl::EncoderConfig config { image.view().width, image.view().height };
    const lijxl::EncodeOptions options { .vardct =
                                             Some(Options { .target_bytes = Some(usize(cap)) }) };
    auto                       encoder = lijxl::Encoder::create(config, options).unwrap();
    encoder.add_box("xml "_bytes, "<metadata/>"_bytes).unwrap();
    encoder.add_frame(image.view()).unwrap();
    EXPECT_TRUE(encoder.add_frame(image.view()).unwrap_err().is_InvalidState());
    EXPECT_TRUE(encoder.add_box("xml "_bytes, "<x/>"_bytes).unwrap_err().is_InvalidState());
    auto data = encoder.finish().unwrap();
    EXPECT_TRUE(data.len() <= cap);
    EXPECT_TRUE(data.len() > cap * 8_usize / 10_usize);
    EXPECT_TRUE(lijxl::decode(data.as_slice()).is_ok());
    EXPECT_TRUE(
        lijxl::encode(image.view(), { .vardct = Some(Options { .target_bytes = Some(64_usize) }) })
            .unwrap_err()
            .is_LimitExceeded());
    EXPECT_TRUE(
        lijxl::encode(image.view(), { .max_output_bytes = 128_usize, .vardct = options.vardct })
            .unwrap_err()
            .is_LimitExceeded());
    EXPECT_TRUE(
        lijxl::encode(image.view(), { .max_working_bytes = 512_usize, .vardct = Some(Options {}) })
            .unwrap_err()
            .is_LimitExceeded());
}

TEST(JxlVarDctEncoder, RejectsConflictingAndUnsupportedSettings) {
    const lijxl::EncoderConfig config { 1_u32, 1_u32 };
    for (auto options : { Options { .quality = Some(f32(-1)) },
                          Options { .quality = Some(f32(101)) },
                          Options { .distance = Some(f32::from_bits(0x7fc00000_u32)) },
                          Options { .distance = Some(f32(26)) },
                          Options { .epf_iters = 4 },
                          Options { .noise = array<f32, 8>::repeat(f32(1)) },
                          Options { .quality = Some(f32(90)), .distance = Some(f32(1)) },
                          Options { .quality = Some(f32(80)), .target_bytes = Some(128_usize) },
                          Options { .distance = Some(f32()), .progressive = Mode::Spectral } }) {
        EXPECT_TRUE(lijxl::Encoder::create(config, { .vardct = Some(options) })
                        .unwrap_err()
                        .is_InvalidData());
    }
    lijxl::EncoderConfig unsupported { 1_u32, 1_u32 };
    unsupported.color.transfer_function = lijxl::TransferFunction::Pq;
    EXPECT_TRUE(lijxl::Encoder::create(unsupported, { .vardct = Some(Options {}) })
                    .unwrap_err()
                    .is_Unsupported());
}

TEST(JxlVarDctEncoder, CoversFlatScansFiltersAndAnimation) {
    const licolor::PixelView flat { 1_u32, 1_u32, Format::Gray8, 1_usize, "\x80"_bytes };
    for (auto effort :
         { lijxl::VarDctEffort::Fast, lijxl::VarDctEffort::Balanced, lijxl::VarDctEffort::Best }) {
        auto data    = compress(flat, { .effort = effort, .progressive = Mode::Spectral });
        auto decoded = lijxl::decode(data.as_slice()).unwrap();
        EXPECT_TRUE(error(flat.bytes, decoded.pixels.bytes()) <= 1);
    }
    const auto image   = pattern();
    auto       encoder = lijxl::Encoder::create(
                             { .width     = 259_u32,
                               .height    = 39_u32,
                               .animation = Some(lijxl::Animation { 100_u32, 1_u32 }) },
                             { .vardct = Some(Options { .progressive = Mode::Quantized,
                                                        .gaborish    = true,
                                                        .epf_iters   = 2,
                                                        .noise = array<f32, 8>::repeat(f32(.01f)) }) })
                             .unwrap();
    encoder.add_frame(image.view(), { .duration = 3_u32 }).unwrap();
    encoder.add_frame(image.view(), { .duration = 5_u32 }).unwrap();
    auto bytes   = encoder.finish().unwrap();
    auto decoder = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    for (auto duration : { 3_u32, 5_u32 }) {
        auto frame = decoder.next_frame().unwrap().unwrap();
        EXPECT_EQ(frame.info.duration, duration);
    }
    EXPECT_TRUE(decoder.next_frame().unwrap().is_none());
}

TEST(JxlVarDctEncoder, PreservesAlphaAndExtraPlanesAcrossDcAndAcGroups) {
    auto image =
        licolor::PixelBuffer::make(2049_u32, 11_u32, Format::GrayAlpha8, 45078_usize).unwrap();
    auto bytes = image.view_mut().bytes;
    for (usize i {}; i < bytes.len(); i += 2_usize) {
        bytes[i]           = u8(87);
        bytes[i + 1_usize] = u8(static_cast<unsigned>(i.to_primitive() % 255));
    }
    array<lijxl::ExtraChannelInfo, 2> info {};
    info[0_usize].type            = lijxl::ExtraChannelType::Depth;
    info[0_usize].bits_per_sample = 16_u8;
    info[1_usize].type            = lijxl::ExtraChannelType::SelectionMask;
    info[1_usize].dim_shift       = 3_u8;
    auto depth = licolor::PixelBuffer::make(2049_u32, 11_u32, Format::Gray16, 45078_usize).unwrap();
    auto mask  = licolor::PixelBuffer::make(257_u32, 2_u32, Format::Gray8, 514_usize).unwrap();
    {
        auto a = depth.view_mut(), b = mask.view_mut();
        for (auto v : a.bytes) v = 177_u8;
        for (auto v : b.bytes) v = 53_u8;
    }
    const array<licolor::PixelView, 2> planes { depth.view(), mask.view() };
    auto                               encoder =
        lijxl::Encoder::create({ .width          = 2049_u32,
                                 .height         = 11_u32,
                                 .format         = Format::GrayAlpha8,
                                 .extra_channels = info.as_slice() },
                               { .vardct = Some(Options { .progressive = Mode::Spectral }) })
            .unwrap();
    encoder.add_frame(image.view(), {}, planes.as_slice()).unwrap();
    auto data    = encoder.finish().unwrap();
    auto decoded = lijxl::decode(data.as_slice()).unwrap();
    for (usize i = 1_usize; i < image.bytes().len(); i += 2_usize)
        EXPECT_EQ(decoded.pixels.bytes()[i], image.bytes()[i]);
    ASSERT_EQ(decoded.extra_planes.len(), 2_usize);
    EXPECT_EQ(decoded.extra_planes[0_usize].pixels.bytes(), depth.bytes());
    for (auto v : decoded.extra_planes[1_usize].pixels.bytes()) EXPECT_EQ(v, 53_u8);
}

TEST(JxlVarDctEncoder, SupportsLinearSixteenBitWithGlobalAlpha) {
    const licolor::PixelView input {
        2_u32,
        1_u32,
        Format::Rgba16,
        16_usize,
        "\x00\x11\x80\x10\xff\xff\xef\xaa\x00\x11\x80\x10\xff\xff\x5a\x55"_bytes
    };
    auto encoder = lijxl::Encoder::create(
                       { .width  = 2_u32,
                         .height = 1_u32,
                         .format = Format::Rgba16,
                         .color  = { .transfer_function = lijxl::TransferFunction::Linear } },
                       { .vardct = Some(Options { .distance = Some(f32(.1f)) }) })
                       .unwrap();
    encoder.add_frame(input).unwrap();
    auto       data    = encoder.finish().unwrap();
    auto       decoded = lijxl::decode(data.as_slice()).unwrap();
    const auto bytes   = decoded.pixels.bytes();
    for (auto p : { 6_usize, 14_usize })
        EXPECT_EQ(bytes.subslice(p, 2_usize), input.bytes.subslice(p, 2_usize));
    for (usize p {}; p < 6_usize; p += 2_usize) {
        const auto diff = int(bytes[p].to_primitive()) - int(input.bytes[p].to_primitive());
        EXPECT_TRUE(diff >= -1 && diff <= 1);
    }
}
