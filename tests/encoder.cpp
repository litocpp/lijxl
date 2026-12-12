#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;
using Format = licolor::PixelFormat;

namespace
{
constexpr auto               pixels = "\x01\x02\x03\x0a\x14\x1e"_bytes;
constexpr licolor::PixelView pair_view { 2_u32, 1_u32, Format::Rgb8, 6_usize, pixels };
constexpr licolor::PixelView patch { 1_u32, 1_u32, Format::Rgb8, 3_usize, "\x40\x50\x60"_bytes };
auto                         timeline_config() -> lijxl::EncoderConfig {
    return { .width     = 2_u32,
             .height    = 1_u32,
             .format    = Format::Rgb8,
             .animation = Some(lijxl::Animation { 60000_u32, 1001_u32, 3_u32, true }) };
}
} // namespace

TEST(JxlEncoder, EncodesNamedLayersAndReferencesWithTimecodes) {
    auto encoder = lijxl::Encoder::create(timeline_config()).unwrap();
    EXPECT_TRUE(encoder.finish().unwrap_err().is_InvalidState());
    encoder
        .add_frame(
            pair_view,
            { .duration = 1_u32, .timecode = 0x01020304_u32, .name = "first"_bytes, .save_as = 1 })
        .unwrap();
    EXPECT_TRUE(encoder.finish().unwrap_err().is_InvalidState());
    encoder.add_frame(patch, { .name = "hidden"_bytes, .blend = { .source = 1 }, .save_as = 2 })
        .unwrap();
    auto moved = rstd::move(encoder);
    EXPECT_TRUE(encoder.add_frame(pair_view).unwrap_err().is_InvalidState());
    moved
        .add_frame(patch,
                   { .duration = 9_u32,
                     .timecode = 0x01020306_u32,
                     .name     = "last"_bytes,
                     .x        = 1,
                     .blend    = { .mode = 1, .source = 2 } })
        .unwrap();
    EXPECT_EQ(moved.frame_count(), 3_usize);
    auto bytes = moved.finish().unwrap();
    EXPECT_TRUE(moved.finish().unwrap_err().is_InvalidState());
    auto dec = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    auto a   = *dec.info().animation;
    EXPECT_EQ(a.ticks_per_second_numerator, 60000_u32);
    EXPECT_EQ(a.ticks_per_second_denominator, 1001_u32);
    EXPECT_EQ(a.loops, 3_u32);
    auto first = dec.next_frame().unwrap().unwrap();
    EXPECT_EQ(first.info.duration, 1_u32);
    EXPECT_EQ(first.info.timecode, 0x01020304_u32);
    EXPECT_EQ(first.info.name.as_slice(), "first"_bytes);
    EXPECT_EQ(first.pixels.bytes(), pixels);
    auto last = dec.next_frame().unwrap().unwrap();
    EXPECT_EQ(last.info.duration, 9_u32);
    EXPECT_EQ(last.info.timecode, 0x01020306_u32);
    EXPECT_EQ(last.info.name.as_slice(), "last"_bytes);
    EXPECT_TRUE(last.info.is_last);
    EXPECT_EQ(last.pixels.bytes(), "\x40\x50\x60\x4a\x64\x7e"_bytes);
    EXPECT_TRUE(dec.next_frame().unwrap().is_none());
    dec.rewind().unwrap();
    auto layer = dec.next_layer().unwrap().unwrap();
    EXPECT_EQ(layer.info.layer->save_as, 1u);
    auto hidden = dec.next_layer().unwrap().unwrap();
    EXPECT_EQ(hidden.info.name.as_slice(), "hidden"_bytes);
    EXPECT_EQ(hidden.info.layer->blend.source, 1u);
    EXPECT_EQ(hidden.info.layer->save_as, 2u);
}

TEST(JxlEncoder, CopiesInputAndKeepsTheLastFrameOnInvalidInput) {
    auto         encoder = lijxl::Encoder::create({ 2_u32, 1_u32 }).unwrap();
    array<u8, 6> bytes { 1_u8, 2_u8, 3_u8, 10_u8, 20_u8, 30_u8 };
    encoder.add_frame({ 2_u32, 1_u32, Format::Rgb8, 6_usize, bytes.as_slice() }).unwrap();
    bytes[0_usize] = 254_u8;
    EXPECT_TRUE(encoder.add_frame(pair_view, { .duration = 2_u32 }).unwrap_err().is_InvalidData());
    EXPECT_TRUE(encoder.add_frame(pair_view, { .timecode = 1_u32 }).unwrap_err().is_InvalidData());
    EXPECT_TRUE(encoder.add_frame(pair_view, { .save_as = 4 }).unwrap_err().is_InvalidData());
    EXPECT_TRUE(
        encoder.add_frame(pair_view, { .blend = { .mode = 5 } }).unwrap_err().is_InvalidData());
    EXPECT_TRUE(encoder.add_box("jxlc"_bytes, pixels).unwrap_err().is_InvalidData());
    EXPECT_EQ(encoder.frame_count(), 1_usize);
    auto encoded = encoder.finish().unwrap();
    auto once    = lijxl::encode(pair_view).unwrap();
    EXPECT_EQ(encoded.as_slice(), once.as_slice());
    auto decoded = lijxl::decode(encoded.as_slice()).unwrap();
    EXPECT_EQ(decoded.pixels.bytes(), pixels);
}

TEST(JxlEncoder, PreservesIndependentExtraPlanesAndDescriptors) {
    array<lijxl::ExtraChannelInfo, 3> channels {};
    channels[0_usize].type            = lijxl::ExtraChannelType::Depth;
    channels[0_usize].bits_per_sample = 16_u8;
    channels[0_usize].name.extend_from_slice("depth"_bytes);
    channels[1_usize].type        = lijxl::ExtraChannelType::Cfa;
    channels[1_usize].cfa_channel = 22_u32;
    channels[2_usize].type        = lijxl::ExtraChannelType::SpotColor;
    channels[2_usize].spot_color  = { f32(1.f), f32(.5f), f32(), f32(.25f) };
    auto encoder = lijxl::Encoder::create({ .width          = 2_u32,
                                            .height         = 1_u32,
                                            .format         = Format::Rgba8,
                                            .extra_channels = channels.as_slice() })
                       .unwrap();
    channels[0_usize].name.clear();
    const licolor::PixelView rgba {
        2_u32, 1_u32, Format::Rgba8, 8_usize, "\x01\x02\x03\x00\x05\x06\x07\xff"_bytes
    };
    const array<licolor::PixelView, 3> planes {
        licolor::PixelView { 2_u32, 1_u32, Format::Gray16, 4_usize, "\x01\x23\xff\xfd"_bytes },
        licolor::PixelView { 2_u32, 1_u32, Format::Gray8, 2_usize, "\x10\x40"_bytes },
        licolor::PixelView { 2_u32, 1_u32, Format::Gray8, 2_usize, "\x20\x80"_bytes }
    };
    EXPECT_TRUE(encoder.add_frame(rgba).unwrap_err().is_InvalidData());
    encoder.add_frame(rgba, {}, planes.as_slice()).unwrap();
    auto bytes = encoder.finish().unwrap();
    auto dec   = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    dec.set_render_spot_colors(false).unwrap();
    const auto ec = dec.extra_channels();
    ASSERT_EQ(ec.len(), 4_usize);
    EXPECT_EQ(ec[1_usize].name.as_slice(), "depth"_bytes);
    EXPECT_EQ(ec[2_usize].cfa_channel, 22_u32);
    EXPECT_EQ(ec[3_usize].spot_color[1_usize], f32(.5f));
    auto frame = dec.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes(), rgba.bytes);
    ASSERT_EQ(frame.extra_planes.len(), 3_usize);
    for (usize i {}; i < planes.len(); ++i)
        EXPECT_EQ(frame.extra_planes[i].pixels.bytes(), planes[i].bytes);
}

TEST(JxlEncoder, SupportsSubsampledExtraChannelsAcrossGroupEdges) {
    auto input = licolor::PixelBuffer::make(257_u32, 13_u32, Format::Gray8, 3341_usize).unwrap();
    array<lijxl::ExtraChannelInfo, 2> channels {};
    channels[0_usize].type      = lijxl::ExtraChannelType::Depth;
    channels[0_usize].dim_shift = 1_u8;
    channels[1_usize].type      = lijxl::ExtraChannelType::SelectionMask;
    channels[1_usize].dim_shift = 3_u8;
    auto encoder                = lijxl::Encoder::create({ .width          = 257_u32,
                                                           .height         = 13_u32,
                                                           .format         = Format::Gray8,
                                                           .extra_channels = channels.as_slice() })
                                      .unwrap();
    auto depth = licolor::PixelBuffer::make(129_u32, 7_u32, Format::Gray8, 903_usize).unwrap();
    auto mask  = licolor::PixelBuffer::make(33_u32, 2_u32, Format::Gray8, 66_usize).unwrap();
    {
        auto view = input.view_mut();
        for (auto v : view.bytes) v = 15_u8;
    }
    {
        auto view = depth.view_mut();
        for (auto v : view.bytes) v = 37_u8;
    }
    {
        auto view = mask.view_mut();
        for (auto v : view.bytes) v = 195_u8;
    }
    const array<licolor::PixelView, 2> planes { depth.view(), mask.view() };
    encoder.add_frame(input.view(), {}, planes.as_slice()).unwrap();
    auto bytes  = encoder.finish().unwrap();
    auto result = lijxl::decode(bytes.as_slice()).unwrap();
    EXPECT_EQ(result.pixels.bytes(), input.bytes());
    ASSERT_EQ(result.extra_planes.len(), 2_usize);
    for (auto v : result.extra_planes[0_usize].pixels.bytes()) EXPECT_EQ(v, 37_u8);
    for (auto v : result.extra_planes[1_usize].pixels.bytes()) EXPECT_EQ(v, 195_u8);
}

TEST(JxlEncoder, WritesPreviewOrientationColorAndBoxes) {
    auto encoder = lijxl::Encoder::create(
                       { .width       = 2_u32,
                         .height      = 1_u32,
                         .orientation = 6_u8,
                         .preview     = Some(lijxl::PreviewInfo { 1_u32, 1_u32 }),
                         .color       = { .transfer_function = lijxl::TransferFunction::Linear } })
                       .unwrap();
    EXPECT_TRUE(encoder.add_frame(pair_view).unwrap_err().is_InvalidState());
    encoder.add_preview(patch).unwrap();
    EXPECT_EQ(encoder.frame_count(), 0_usize);
    EXPECT_TRUE(encoder.add_preview(patch).unwrap_err().is_InvalidState());
    encoder.add_frame(pair_view).unwrap();
    encoder.add_box("xml "_bytes, "<x/>"_bytes).unwrap();
    auto stream = encoder.finish().unwrap();
    auto dec    = lijxl::Decoder::open(stream.as_slice()).unwrap();
    EXPECT_EQ(dec.info().width, 1_u32);
    EXPECT_EQ(dec.info().height, 2_u32);
    EXPECT_TRUE(dec.info().transfer_function == lijxl::TransferFunction::Linear);
    EXPECT_EQ(dec.container().boxes()[2_usize].payload, "<x/>"_bytes);
    auto preview = dec.preview().unwrap().unwrap();
    EXPECT_EQ(preview.pixels.bytes(), patch.bytes);
    auto frame = dec.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes(), pixels);
}

TEST(JxlEncoder, EnforcesLimitsAndFrameState) {
    auto cfg     = timeline_config();
    auto encoder = lijxl::Encoder::create(cfg, { .max_frames = 1_usize }).unwrap();
    encoder.add_frame(pair_view, { .duration = 1_u32 }).unwrap();
    EXPECT_TRUE(encoder.add_frame(pair_view).unwrap_err().is_LimitExceeded());
    auto bytes = encoder.finish().unwrap();
    auto limited =
        lijxl::Encoder::create(cfg, { .max_output_bytes = bytes.len() - 1_usize }).unwrap();
    EXPECT_TRUE(
        limited.add_frame(pair_view, { .duration = 1_u32 }).unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(
        lijxl::encode(pair_view, { .max_working_bytes = 0_usize }).unwrap_err().is_LimitExceeded());
    cfg.animation->ticks_per_second_denominator = 0_u32;
    EXPECT_TRUE(lijxl::Encoder::create(cfg).unwrap_err().is_InvalidData());
}

TEST(JxlEncoder, HandlesAllEffortsAndRepeatedColors) {
    auto image = licolor::PixelBuffer::make(259_u32, 257_u32, Format::Rgba8, 266252_usize).unwrap();
    auto data  = image.view_mut().bytes;
    for (usize i {}; i < data.len(); ++i)
        data[i] = u8(static_cast<unsigned>((i.to_primitive() / 32 + i.to_primitive() % 4) % 7));
    usize fast {};
    for (auto effort : { lijxl::LosslessEffort::Fast,
                         lijxl::LosslessEffort::Balanced,
                         lijxl::LosslessEffort::Best }) {
        auto bytes   = lijxl::encode(image.view(), { .effort = effort }).unwrap();
        auto decoded = lijxl::decode(bytes.as_slice()).unwrap();
        EXPECT_EQ(decoded.pixels.bytes(), image.bytes());
        if (effort == lijxl::LosslessEffort::Fast)
            fast = bytes.len();
        else
            EXPECT_TRUE(bytes.len() < fast);
    }
}

TEST(JxlEncoder, CopiesPatchesFromAReferenceOnlyFrame) {
    auto                         e = lijxl::Encoder::create({ 2_u32, 1_u32 }).unwrap();
    const array<lijxl::Patch, 1> patches { lijxl::Patch { 1, 0, 0, 1, 1, 1, 0 } };
    EXPECT_TRUE(
        e.add_frame(pair_view, { .patches = patches.as_slice() }).unwrap_err().is_InvalidData());
    e.add_frame(patch, { .save_as = 1, .save_before_color = true, .reference_only = true })
        .unwrap();
    EXPECT_TRUE(e.finish().unwrap_err().is_InvalidState());
    EXPECT_TRUE(e.add_frame(patch, { .blend = { .source = 1 } }).unwrap_err().is_InvalidData());
    e.add_frame(pair_view, { .patches = patches.as_slice() }).unwrap();
    auto encoded = e.finish().unwrap();
    auto image   = lijxl::decode(encoded.as_slice()).unwrap();
    EXPECT_EQ(image.pixels.bytes(), "\x01\x02\x03\x40\x50\x60"_bytes);
}
TEST(JxlEncoder, WritesBinary32WithInterleavedFloatingDepth) {
    const array<f32, 8>               values { f32::from_bits(0x80000000_u32),
                                               f32::from_bits(1_u32),
                                               f32(-1.25f),
                                               f32(.5f),
                                               f32(2.f),
                                               f32::from_bits(0x7f7fffff_u32),
                                               f32(.25f),
                                               f32(-2.f) };
    array<lijxl::ExtraChannelInfo, 1> extra {};
    extra[0_usize].type                     = lijxl::ExtraChannelType::Depth;
    extra[0_usize].bits_per_sample          = 32_u8;
    extra[0_usize].exponent_bits_per_sample = 8_u8;
    auto encoder = lijxl::Encoder::create({ .width          = 2_u32,
                                            .height         = 1_u32,
                                            .format         = lijxl::FloatFormat::RgbF32,
                                            .extra_channels = extra.as_slice() })
                       .unwrap();
    EXPECT_TRUE(encoder.add_frame(pair_view).unwrap_err().is_InvalidData());
    EXPECT_TRUE(
        encoder.add_frame_f32({ 1_u32, 1_u32, values.as_slice() }).unwrap_err().is_InvalidData());
    encoder.add_frame_f32({ 2_u32, 1_u32, values.as_slice() }).unwrap();
    auto bytes   = encoder.finish().unwrap();
    auto decoder = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    EXPECT_EQ(decoder.info().exponent_bits_per_sample, 8_u8);
    auto decoded = decoder.next_frame_f32().unwrap().unwrap();
    ASSERT_EQ(decoded.samples.len(), values.len());
    for (usize i {}; i < values.len(); ++i)
        EXPECT_EQ(decoded.samples[i].to_bits(), values[i].to_bits());
}

TEST(JxlEncoder, WritesBinary16PreviewAndImage) {
    const array<u16, 6> samples { 0x0000_u16, 0x8000_u16, 0x0001_u16,
                                  0x8001_u16, 0x7bff_u16, 0xfbff_u16 };
    auto encoder = lijxl::Encoder::create({ .width   = 3_u32,
                                            .height  = 2_u32,
                                            .format  = lijxl::FloatFormat::GrayF16,
                                            .preview = Some(lijxl::PreviewInfo { 1_u32, 1_u32 }) })
                       .unwrap();
    encoder.add_preview_f16({ 1_u32, 1_u32, samples.as_slice().subslice(0_usize, 1_usize) })
        .unwrap();
    encoder.add_frame_f16({ 3_u32, 2_u32, samples.as_slice() }).unwrap();
    auto bytes   = encoder.finish().unwrap();
    auto decoder = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    auto decoded = decoder.next_frame_f16().unwrap().unwrap();
    EXPECT_EQ(decoded.samples.as_slice(), samples.as_slice());
}

TEST(JxlEncoder, PricesIncompressibleSamplesAndPreservesFullWidthTiming) {
    auto image = licolor::PixelBuffer::make(113_u32, 73_u32, Format::Rgb8, 24747_usize).unwrap();
    auto data  = image.view_mut().bytes;
    unsigned state = 737;
    for (auto b : data) {
        state = state * 1664525u + 1013904223u;
        b     = u8(state >> 24);
    }
    auto balanced = lijxl::encode(image.view()).unwrap();
    auto best     = lijxl::encode(image.view(), { .effort = lijxl::LosslessEffort::Best }).unwrap();
    EXPECT_TRUE(best.len() <= balanced.len());
    auto result = lijxl::decode(best.as_slice()).unwrap();
    EXPECT_EQ(result.pixels.bytes(), image.bytes());
    auto config             = timeline_config();
    config.animation->loops = 0xffffffff_u32;
    auto encoder            = lijxl::Encoder::create(config).unwrap();
    encoder.add_frame(pair_view, { .duration = 0xfffffffe_u32, .timecode = 0x87654321_u32 })
        .unwrap();
    auto bytes   = encoder.finish().unwrap();
    auto decoder = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    EXPECT_EQ(decoder.loop_count(), 0xffffffff_u32);
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.info.duration, 0xfffffffe_u32);
    EXPECT_EQ(frame.info.timecode, 0x87654321_u32);
}

TEST(JxlEncoder, BlendsSeparateDepthOnACroppedAnimationFrame) {
    auto                              cfg = timeline_config();
    array<lijxl::ExtraChannelInfo, 1> channels {};
    channels[0_usize].type                     = lijxl::ExtraChannelType::Depth;
    channels[0_usize].bits_per_sample          = 16_u8;
    cfg.extra_channels                         = channels.as_slice();
    auto                               encoder = lijxl::Encoder::create(cfg).unwrap();
    const array<licolor::PixelView, 1> depth { licolor::PixelView {
        2_u32, 1_u32, Format::Gray16, 4_usize, "\x01\x23\xff\xfd"_bytes } };
    const array<licolor::PixelView, 1> delta { licolor::PixelView {
        2_u32, 1_u32, Format::Gray16, 4_usize, "\x00\x00\x00\x02"_bytes } };
    const array<lijxl::BlendInfo, 1>   add { lijxl::BlendInfo { .mode = 1, .source = 1 } };
    encoder.add_frame(pair_view, { .duration = 2_u32, .save_as = 1 }, depth.as_slice()).unwrap();
    encoder
        .add_frame(
            pair_view,
            { .duration = 3_u32, .x = -1, .blend = { .source = 1 }, .extra_blend = add.as_slice() },
            delta.as_slice())
        .unwrap();
    auto bytes   = encoder.finish().unwrap();
    auto decoder = lijxl::Decoder::open(bytes.as_slice()).unwrap();
    EXPECT_EQ(decoder.skip_frames(1_usize).unwrap(), 1_usize);
    auto frame = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(frame.pixels.bytes(), "\x0a\x14\x1e\x0a\x14\x1e"_bytes);
    ASSERT_EQ(frame.extra_planes.len(), 1_usize);
    EXPECT_EQ(frame.extra_planes[0_usize].pixels.bytes(), "\x01\x25\xff\xfd"_bytes);
    decoder.rewind().unwrap();
    decoder.skip_frames(1_usize).unwrap();
    auto raw = decoder.next_layer().unwrap().unwrap();
    EXPECT_EQ(raw.info.layer->x, -1);
    EXPECT_EQ(raw.info.layer->extra_blend[0_usize].mode, 1u);
    EXPECT_EQ(raw.extra_planes[0_usize].pixels.bytes(), delta[0_usize].bytes);
}
