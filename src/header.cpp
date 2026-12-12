module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :entropy;
import :icc;
import :channels;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
auto read_enum(Bits& bits) -> JxlResult<unsigned> {
    return bits.field({ 0, 0 }, { 0, 1 }, { 4, 2 }, { 6, 18 });
}

auto skip_extensions(Bits& bits) -> JxlResult<empty> {
    auto  mask = rstd_try(read_varint(bits));
    usize length {};
    while (mask != 0) {
        const auto count = rstd_try(read_varint(bits));
        if (count > (usize::MAX - length).to_primitive()) return Err(Error::InvalidData());
        length += usize(static_cast<rstd::size_t>(count));
        mask &= mask - 1;
    }
    return bits.skip(length);
}

auto read_name(Bits& bits, Workspace& work) -> JxlResult<Buffer<u8>> {
    const auto n = rstd_try(bits.field({ 0, 0 }, { 4, 0 }, { 5, 16 }, { 10, 48 }));
    if (! n) return Ok(Buffer<u8> {});
    auto bytes = rstd_try(work.make<u8>(usize(n)));
    for (auto byte : bytes) byte = u8(rstd_try(bits.read(8)));
    return Ok(rstd::move(bytes));
}

auto read_animation(Bits& bits) -> JxlResult<Animation> {
    Animation a;
    a.ticks_per_second_numerator =
        u32(rstd_try(bits.field({ 0, 100 }, { 0, 1000 }, { 10, 1 }, { 30, 1 })));
    a.ticks_per_second_denominator =
        u32(rstd_try(bits.field({ 0, 1 }, { 0, 1001 }, { 8, 1 }, { 10, 1 })));
    a.loops          = u32(rstd_try(bits.field({ 0, 0 }, { 3, 0 }, { 16, 0 }, { 32, 0 })));
    a.have_timecodes = rstd_try(bits.read(1)) != 0;
    return Ok(a);
}

struct Size {
    unsigned width, height;
};

auto read_size(Bits& bits, bool preview = false) -> JxlResult<Size> {
    const auto small     = rstd_try(bits.read(1));
    auto       dimension = [&]() -> JxlResult<unsigned> {
        if (preview) {
            if (small)
                return Ok(8u * rstd_try(bits.field({ 0, 16 }, { 0, 32 }, { 5, 1 }, { 9, 33 })));
            return bits.field({ 6, 1 }, { 8, 65 }, { 10, 321 }, { 12, 1345 });
        }
        if (small) return Ok((rstd_try(bits.read(5)) + 1) * 8);
        return bits.field(dimension_fields);
    };
    const auto height = rstd_try(dimension());
    const auto ratio  = rstd_try(bits.read(3));
    if (ratio == 0) return Ok(Size { rstd_try(dimension()), height });
    constexpr array<unsigned, 7> numerators { 1u, 6u, 4u, 3u, 16u, 5u, 2u };
    constexpr array<unsigned, 7> denominators { 1u, 5u, 3u, 2u, 9u, 4u, 1u };
    const auto                   i     = usize(ratio - 1);
    const auto                   width = rstd::uint64_t(height) * numerators[i] / denominators[i];
    if (width > (1u << 30)) return Err(Error::LimitExceeded());
    return Ok(Size { static_cast<unsigned>(width), height });
}

auto read_depth(Bits& bits, auto& channel) -> JxlResult<empty> {
    const bool floating = rstd_try(bits.read(1)) != 0;
    unsigned   depth, exponent = 0;
    if (floating) {
        depth    = rstd_try(bits.field({ 0, 32 }, { 0, 16 }, { 0, 24 }, { 6, 1 }));
        exponent = rstd_try(bits.read(4)) + 1;
        if (exponent < 2 || exponent > 8 || depth < exponent + 3 || depth > exponent + 24)
            return Err(Error::InvalidData());
    } else {
        depth = rstd_try(bits.field({ 0, 8 }, { 0, 10 }, { 0, 12 }, { 6, 1 }));
        if (depth > 31) return Err(Error::InvalidData());
    }
    channel.bits_per_sample          = u8(depth);
    channel.exponent_bits_per_sample = u8(exponent);
    return Ok(empty {});
}

auto read_extra(Bits& bits, Workspace& work) -> JxlResult<ExtraChannelInfo> {
    ExtraChannelInfo channel;
    if (rstd_try(bits.read(1))) return Ok(rstd::move(channel));
    const auto type = rstd_try(read_enum(bits));
    if (type > 6 && type != 16) return Err(Error::InvalidData());
    channel.type = static_cast<ExtraChannelType>(type);
    rstd_try(read_depth(bits, channel));
    const auto shift = rstd_try(bits.field({ 0, 0 }, { 0, 3 }, { 0, 4 }, { 3, 1 }));
    if (shift > 3) return Err(Error::InvalidData());
    channel.dim_shift = u8(shift);
    channel.name      = rstd_try(read_name(bits, work));
    if (channel.type == ExtraChannelType::Alpha)
        channel.alpha_premultiplied = rstd_try(bits.read(1)) != 0;
    if (channel.type == ExtraChannelType::SpotColor)
        for (auto& v : channel.spot_color) v = f32(rstd_try(bits.read_f16()));
    if (channel.type == ExtraChannelType::Cfa)
        channel.cfa_channel = u32(rstd_try(bits.field({ 0, 1 }, { 2, 0 }, { 4, 3 }, { 8, 19 })));
    return Ok(rstd::move(channel));
}

auto read_chromaticity(Bits& bits) -> JxlResult<licolor::Chromaticity> {
    auto coordinate = [&]() -> JxlResult<f64> {
        const auto v =
            rstd_try(bits.field({ 19, 0 }, { 19, 524288 }, { 20, 1048576 }, { 21, 2097152 }));
        return Ok(f64(unpack_residual(v)) / f64(1000000));
    };
    const auto x = rstd_try(coordinate());
    return Ok(licolor::Chromaticity { x, rstd_try(coordinate()) });
}

auto read_color_encoding(Bits& bits, Header& header) -> JxlResult<empty> {
    if (rstd_try(bits.read(1))) return Ok(empty {});
    auto&      color    = header.original_color;
    const auto embedded = rstd_try(bits.read(1));
    const auto space    = rstd_try(read_enum(bits));
    if (space > 1) return Err(Error::Unsupported());
    header.grayscale = space == 1;
    if (embedded) {
        color.transfer_function = TransferFunction::Icc;
        return Ok(empty {});
    }
    switch (rstd_try(read_enum(bits))) {
    case 1: break;
    case 2: color.white_point = rstd_try(read_chromaticity(bits)); break;
    case 10: color.white_point = licolor::Chromaticity::equal_energy(); break;
    case 11: color.white_point = licolor::Chromaticity::dci(); break;
    default: return Err(Error::InvalidData());
    }
    if (! header.grayscale) {
        switch (rstd_try(read_enum(bits))) {
        case 1: break;
        case 2:
            color.primaries.red   = rstd_try(read_chromaticity(bits));
            color.primaries.green = rstd_try(read_chromaticity(bits));
            color.primaries.blue  = rstd_try(read_chromaticity(bits));
            break;
        case 9: color.primaries = licolor::RgbPrimaries::rec2020(); break;
        case 11: color.primaries = licolor::RgbPrimaries::p3(); break;
        default: return Err(Error::InvalidData());
        }
    }
    if (rstd_try(bits.read(1))) {
        const auto gamma        = rstd_try(bits.read(24));
        color.transfer_function = TransferFunction::Gamma;
        color.gamma             = u32(gamma);
    } else {
        switch (rstd_try(read_enum(bits))) {
        case 1: color.transfer_function = TransferFunction::Bt709; break;
        case 8: color.transfer_function = TransferFunction::Linear; break;
        case 13: break;
        case 16: color.transfer_function = TransferFunction::Pq; break;
        case 17: color.transfer_function = TransferFunction::Dci; break;
        case 18: color.transfer_function = TransferFunction::Hlg; break;
        default: return Err(Error::InvalidData());
        }
    }
    const auto intent = rstd_try(read_enum(bits));
    if (intent > 3) return Err(Error::InvalidData());
    color.rendering_intent = static_cast<licolor::RenderingIntent>(intent);
    return Ok(empty {});
}

auto read_tone_mapping(Bits& bits, ToneMapping& tone) -> JxlResult<empty> {
    if (rstd_try(bits.read(1))) return Ok(empty {});
    tone.intensity_target        = f32(rstd_try(bits.read_f16()));
    tone.min_nits                = f32(rstd_try(bits.read_f16()));
    tone.relative_to_max_display = rstd_try(bits.read(1)) != 0;
    tone.linear_below            = f32(rstd_try(bits.read_f16()));
    if (tone.intensity_target <= f32() || tone.min_nits < f32() ||
        tone.min_nits > tone.intensity_target || tone.linear_below < f32() ||
        (tone.relative_to_max_display && tone.linear_below > f32(1.f)))
        return Err(Error::InvalidData());
    return Ok(empty {});
}

auto read_image_fields(Bits& bits, ParsedMetadata& parsed, Workspace& work) -> JxlResult<empty> {
    auto&      metadata = parsed.image;
    const bool more     = rstd_try(bits.read(1)) != 0;
    if (more) {
        metadata.header.source_orientation = u8(1 + rstd_try(bits.read(3)));
        if (metadata.header.source_orientation > u8(4))
            rstd::mem::swap(metadata.header.width, metadata.header.height);
        if (rstd_try(bits.read(1))) rstd_try(read_size(bits));
        if (rstd_try(bits.read(1))) {
            auto size = rstd_try(read_size(bits, true));
            if (metadata.header.source_orientation > u8(4))
                rstd::mem::swap(size.width, size.height);
            metadata.header.preview = Some(PreviewInfo { u32(size.width), u32(size.height) });
        }
        if (rstd_try(bits.read(1)))
            metadata.header.animation = Some(rstd_try(read_animation(bits)));
    }

    rstd_try(read_depth(bits, metadata.header));
    rstd_try(bits.skip(usize(1))); // 16-bit working buffer hint.
    const auto extra = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 4, 2 }, { 12, 1 }));
    if (extra) {
        parsed.extra = rstd_try(work.reserve<ExtraChannelInfo>(usize(extra)));
        for (unsigned i = 0; i < extra; ++i) {
            auto channel = rstd_try(read_extra(bits, work));
            if (! metadata.header.alpha && channel.type == ExtraChannelType::Alpha) {
                metadata.header.alpha                          = true;
                metadata.header.alpha_bits_per_sample          = channel.bits_per_sample;
                metadata.header.alpha_exponent_bits_per_sample = channel.exponent_bits_per_sample;
                metadata.header.alpha_channel                  = Some(usize(i));
            }
            parsed.extra.push(rstd::move(channel));
        }
        metadata.extra = parsed.extra.as_slice();
    }
    metadata.xyb = rstd_try(bits.read(1)) != 0;
    rstd_try(read_color_encoding(bits, metadata.header));
    if (more) rstd_try(read_tone_mapping(bits, metadata.header.tone_mapping));
    return skip_extensions(bits);
}

auto read_section_ids(Bits& bits, unsigned count, Workspace& work) -> JxlResult<Buffer<unsigned>> {
    auto code   = rstd_try(EntropyCode::read(bits, 8, work));
    auto reader = rstd_try(EntropyReader::begin(bits, code, work, usize(count + 1)));
    auto ids    = rstd_try(work.make<unsigned>(usize(count)));
    rstd_try(read_permutation(bits, reader, 0, count, work, [&](unsigned id, unsigned position) {
        ids[usize(position)] = id;
    }));
    rstd_try(reader.finish());
    return Ok(rstd::move(ids));
}

auto read_sections(Bits& bits, unsigned count, Workspace& work) -> JxlResult<Buffer<slice<u8>>> {
    const auto permuted = rstd_try(bits.read(1));
    if (bits.remaining() < usize(12 * count)) return Err(Error::UnexpectedEof());
    Option<Buffer<unsigned>> ids;
    if (permuted) ids = Some(rstd_try(read_section_ids(bits, count, work)));
    rstd_try(bits.align());
    auto sizes = rstd_try(work.make<unsigned>(usize(count)));
    for (auto& size : sizes) {
        size = rstd_try(bits.field(section_fields));
    }
    rstd_try(bits.align());
    auto sections = rstd_try(work.make<slice<u8>>(usize(count)));
    for (usize i {}; i < sizes.len(); ++i) {
        const auto id = ids.is_some() ? usize((*ids)[i]) : i;
        sections[id]  = rstd_try(bits.take_bytes(usize(sizes[i])));
    }
    return Ok(rstd::move(sections));
}

auto read_passes(Bits& bits) -> JxlResult<Passes> {
    Passes passes;
    passes.count = rstd_try(bits.field({ 0, 1 }, { 0, 2 }, { 0, 3 }, { 3, 4 }));
    if (passes.count == 1) return Ok(passes);

    const auto levels = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 0, 2 }, { 1, 3 }));
    if (levels > passes.count) return Err(Error::InvalidData());
    for (unsigned i = 0; i + 1 < passes.count; ++i)
        passes.shifts[usize(i)] = rstd_try(bits.read(2));
    array<unsigned, 4> shifts {};
    for (unsigned i = 0; i < levels; ++i) {
        const auto shift = rstd_try(bits.read(2));
        if (i && shift >= shifts[usize(i - 1)]) return Err(Error::InvalidData());
        shifts[usize(i)] = shift;
    }
    unsigned previous = 0;
    auto     next     = 3u;
    for (unsigned i = 0; i < levels; ++i) {
        const auto pass = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 0, 2 }, { 3, 0 }));
        if (pass >= passes.count || (i && pass <= previous)) return Err(Error::InvalidData());
        previous = pass;
        while (next > shifts[usize(i)]) passes.by_shift[usize(--next)] = pass;
    }
    while (next) passes.by_shift[usize(--next)] = passes.count - 1;
    return Ok(passes);
}

auto read_filter(Bits& bits, bool modular) -> JxlResult<LoopFilter> {
    LoopFilter filter;
    if (rstd_try(bits.read(1))) return Ok(filter);
    filter.gab = rstd_try(bits.read(1)) != 0;
    if (filter.gab && rstd_try(bits.read(1))) {
        for (usize i {}; i < filter.gab_weights.len(); i += usize(2)) {
            auto& adjacent = filter.gab_weights[i];
            auto& diagonal = filter.gab_weights[i + usize(1)];
            adjacent       = rstd_try(bits.read_f16());
            diagonal       = rstd_try(bits.read_f16());
            if (f32(1.0f + 4.0f * (adjacent + diagonal)).abs() < f32(1e-8f))
                return Err(Error::InvalidData());
        }
    }
    filter.epf_iters = rstd_try(bits.read(2));
    if (filter.epf_iters) {
        if (! modular && rstd_try(bits.read(1))) {
            for (auto& v : filter.sharpness) v = rstd_try(bits.read_f16());
        }
        if (rstd_try(bits.read(1))) {
            for (auto& scale : filter.channel_scale) scale = rstd_try(bits.read_f16());
            // The two reserved weight thresholds must also be finite.
            rstd_try(bits.read_f16());
            rstd_try(bits.read_f16());
        }
        if (rstd_try(bits.read(1))) {
            if (! modular) filter.quant_multiplier = rstd_try(bits.read_f16());
            filter.pass0_scale = rstd_try(bits.read_f16());
            filter.pass2_scale = rstd_try(bits.read_f16());
            filter.border_mul  = rstd_try(bits.read_f16());
        }
        if (modular) filter.sigma = rstd_try(bits.read_f16());
        if (filter.sigma < 1e-8f) return Err(Error::InvalidData());
    }
    rstd_try(skip_extensions(bits));
    return Ok(filter);
}

auto read_chroma(Bits& bits) -> JxlResult<Chroma> {
    const auto cb = rstd_try(bits.read(2));
    const auto y  = rstd_try(bits.read(2));
    const auto cr = rstd_try(bits.read(2));
    if (cb || cr) return Err(Error::Unsupported());
    constexpr array<Chroma, 4> modes {
        Chroma {}, Chroma { 1, 1 }, Chroma { 1, 0 }, Chroma { 0, 1 }
    };
    return Ok(modes[usize(y)]);
}

auto read_blend(Bits& bits, usize channels, bool partial) -> JxlResult<Blend> {
    Blend blend;
    blend.mode = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 0, 2 }, { 2, 3 }));
    if (blend.mode > 4) return Err(Error::InvalidData());
    const bool weighted = channels != usize() && (blend.mode == 2 || blend.mode == 3);
    if (weighted) {
        blend.alpha = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 0, 2 }, { 3, 3 }));
        if (usize(blend.alpha) >= channels) return Err(Error::InvalidData());
    }
    if (weighted || blend.mode == 4) blend.clamp = rstd_try(bits.read(1)) != 0;
    if (partial || blend.mode) blend.source = rstd_try(bits.read(2));
    return Ok(blend);
}

auto read_layer(Bits& bits, Frame& frame, Workspace& work, bool preview) -> JxlResult<empty> {
    const auto& header       = frame.metadata.header;
    const auto  canvas_width = frame.output_width, canvas_height = frame.output_height;
    if (rstd_try(bits.read(1))) {
        if (preview) return Err(Error::InvalidData());
        constexpr Fields dimensions {
            Field { 8, 0 }, Field { 11, 256 }, Field { 14, 2304 }, Field { 30, 18688 }
        };
        if (! frame.reference_only) {
            auto position = [&]() -> JxlResult<int> {
                const auto v = rstd_try(bits.field(dimensions));
                const auto n = static_cast<int>(v >> 1);
                return Ok(v & 1 ? -1 - n : n);
            };
            frame.x0 = rstd_try(position());
            frame.y0 = rstd_try(position());
        }
        frame.output_width  = rstd_try(bits.field(dimensions));
        frame.output_height = rstd_try(bits.field(dimensions));
        if (! frame.output_width || ! frame.output_height) return Err(Error::InvalidData());
    }
    const bool partial = frame.x0 > 0 || frame.y0 > 0 ||
                         rstd::int64_t(frame.x0) + frame.output_width < canvas_width ||
                         rstd::int64_t(frame.y0) + frame.output_height < canvas_height;
    if (! frame.reference_only) {
        const auto channels = frame.metadata.extra.len();
        frame.blend         = rstd_try(read_blend(bits, channels, partial));
        if (preview && frame.blend.mode) return Err(Error::InvalidData());
        if (channels != usize()) {
            frame.extra_blend = rstd_try(work.make<Blend>(channels));
            for (auto& blend : frame.extra_blend) {
                blend = rstd_try(read_blend(bits, channels, partial));
                if (preview && blend.mode) return Err(Error::InvalidData());
            }
        }
        if (header.animation.is_some()) {
            frame.info.duration =
                u32(rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 8, 0 }, { 32, 0 })));
            if (header.animation->have_timecodes)
                frame.info.timecode = u32(rstd_try(bits.read(32)));
        }
        frame.info.is_last = rstd_try(bits.read(1)) != 0;
    } else {
        frame.info.is_last = false;
    }
    if (! frame.info.is_last) frame.save_as = rstd_try(bits.read(2));
    if (frame.reference_only || (frame.can_reference() && ! frame.blend.mode && ! partial))
        frame.save_before = rstd_try(bits.read(1)) != 0 && ! preview;
    if (frame.reference_only && ! frame.save_before && partial) return Err(Error::InvalidData());
    return Ok(empty {});
}

auto read_sampling(Bits& bits, Frame& frame, Workspace& work) -> JxlResult<empty> {
    if (frame.ycbcr) frame.chroma = rstd_try(read_chroma(bits));
    frame.upsampling_shift = rstd_try(bits.read(2));
    const auto channels    = frame.metadata.extra;
    if (! channels.is_empty()) {
        frame.extra_shifts = rstd_try(work.make<unsigned>(channels.len()));
        for (usize i {}; i < channels.len(); ++i) {
            const auto shift = rstd_try(bits.read(2)) + channels[i].dim_shift.to_primitive();
            if (shift > 3 || shift < frame.upsampling_shift) return Err(Error::InvalidData());
            if (frame.patches && frame.upsampling_shift && shift != frame.upsampling_shift)
                return Err(Error::InvalidData());
            frame.extra_shifts[i] = shift - frame.upsampling_shift;
        }
    }
    return Ok(empty {});
}

auto read_frame_fields(Bits& bits, const Metadata& metadata, Workspace& work, bool preview)
    -> JxlResult<Frame> {
    Frame frame;
    frame.metadata      = metadata;
    auto& header        = frame.metadata.header;
    frame.output_width  = header.coded_width().to_primitive();
    frame.output_height = header.coded_height().to_primitive();
    if (rstd_try(bits.read(1))) {
        frame.grid = rstd_try(GroupGrid::make(header, 256));
        if (metadata.xyb) frame.x_multiplier = 0.8f;
        return Ok(rstd::move(frame));
    }
    const auto type = rstd_try(bits.read(2));
    if (preview && type != 0) return Err(Error::InvalidData());
    frame.reference_only = type == 2;
    frame.modular        = rstd_try(bits.read(1)) != 0;
    const auto flags     = rstd_try(read_varint(bits));
    if (flags & ~rstd::uint64_t(128 | 32 | 16 | 2 | 1)) return Err(Error::Unsupported());
    frame.noise   = (flags & 1) != 0;
    frame.splines = (flags & 16) != 0;
    frame.patches = (flags & 2) != 0;
    frame.use_dc  = (flags & 32) != 0;
    if (frame.use_dc && frame.modular) return Err(Error::InvalidData());
    frame.skip_smoothing = (flags & 128) != 0;
    frame.ycbcr          = ! metadata.xyb && rstd_try(bits.read(1));
    if (! frame.use_dc) rstd_try(read_sampling(bits, frame, work));
    unsigned dim = 256;
    if (frame.modular) {
        dim = 128u << rstd_try(bits.read(2));
    } else if (metadata.xyb) {
        auto multiplier = [](unsigned v) {
            return f32(0.8f).powf(f32(static_cast<float>(v) - 2.0f)).to_primitive();
        };
        frame.x_multiplier = multiplier(rstd_try(bits.read(3)));
        frame.b_multiplier = multiplier(rstd_try(bits.read(3)));
    }
    Passes passes;
    if (! frame.reference_only) passes = rstd_try(read_passes(bits));
    if (type == 1) {
        frame.info.is_last = false;
        frame.dc_level     = 1 + rstd_try(bits.read(2));
        if (frame.use_dc && frame.dc_level == 4) return Err(Error::InvalidData());
        frame.output_width  = ((frame.output_width - 1) >> (3 * frame.dc_level)) + 1;
        frame.output_height = ((frame.output_height - 1) >> (3 * frame.dc_level)) + 1;
    } else {
        rstd_try(read_layer(bits, frame, work, preview));
    }
    if (usize(frame.output_width) > usize::MAX / usize(frame.output_height))
        return Err(Error::LimitExceeded());
    const auto w       = u32(((frame.output_width - 1) >> frame.upsampling_shift) + 1);
    const auto h       = u32(((frame.output_height - 1) >> frame.upsampling_shift) + 1);
    const bool rotated = header.source_orientation > u8(4);
    header.width       = rotated ? h : w;
    header.height      = rotated ? w : h;
    frame.grid         = rstd_try(GroupGrid::make(header, dim, passes));
    frame.info.name    = rstd_try(read_name(bits, work));
    frame.filter       = rstd_try(read_filter(bits, frame.modular));
    rstd_try(skip_extensions(bits));
    return Ok(rstd::move(frame));
}
} // namespace

auto Header::transfer_curve() const -> Option<licolor::TransferCurve> {
    using Curve = licolor::TransferCurve;
    switch (transfer_function) {
    case TransferFunction::Icc: return {};
    case TransferFunction::Srgb: return Some(Curve::srgb());
    case TransferFunction::Linear: return Some(Curve::linear());
    case TransferFunction::Bt709: return Some(Curve::bt709_linear_extension());
    case TransferFunction::Pq: return Curve::pq(tone_mapping.intensity_target.as_cast<f64>());
    case TransferFunction::Hlg: return Curve::hlg(tone_mapping.intensity_target.as_cast<f64>());
    case TransferFunction::Dci: return Some(Curve::dci());
    case TransferFunction::Gamma:
        if (gamma < u32((10000000u + 8191) / 8192) || gamma > u32(10000000u)) return {};
        return Curve::power(gamma.as_cast<f64>() / f64(10000000));
    }
    return {};
}

auto structured_encoding(const Header& header, licolor::TransferCurve curve)
    -> JxlResult<licolor::ColorEncoding> {
    using Encoding    = licolor::ColorEncoding;
    const auto color  = header.pixel_color();
    auto       result = header.grayscale ? Encoding::gray(curve, color.white_point)
                                         : Encoding::rgb(curve, color.primaries, color.white_point);
    if (result.is_err()) return Err(color_error(result.unwrap_err()));
    return Ok(result.unwrap());
}

auto prepare_opsin(Metadata& metadata) -> JxlResult<empty> {
    const auto& h      = metadata.header;
    auto&       matrix = metadata.opsin.matrix;
    const auto  color  = h.pixel_color();
    if (color.primaries != ColorDescription::srgb_primaries ||
        color.white_point != licolor::Chromaticity::d65()) {
        auto linear = rstd_try(structured_encoding(h, licolor::TransferCurve::linear()));
        if (metadata.xyb && ! h.grayscale) {
            auto source = licolor::ColorEncoding::rgb(licolor::TransferCurve::linear(),
                                                      ColorDescription::srgb_primaries);
            if (source.is_err()) return Err(color_error(source.unwrap_err()));
            auto conversion = licolor::ColorTransform::make(source.unwrap(), rstd::move(linear));
            if (conversion.is_err()) return Err(color_error(conversion.unwrap_err()));
            // Convert each inverse Opsin column once, while it is still in linear light.
            for (usize c {}; c < usize(3); ++c) {
                const auto converted = conversion->apply(
                    { f64(matrix[c]), f64(matrix[c + usize(3)]), f64(matrix[c + usize(6)]) });
                for (usize i {}; i < usize(3); ++i)
                    matrix[i * usize(3) + c] = converted[i].as_cast<f32>().to_primitive();
            }
        }
    }
    if (metadata.xyb) {
        const float scale = 255.0f / h.tone_mapping.intensity_target.to_primitive();
        for (auto& v : matrix) v *= scale;
    }
    return Ok(empty {});
}

auto read_metadata(Bits& bits, Workspace& work, usize max_icc_bytes) -> JxlResult<ParsedMetadata> {
    if (rstd_try(bits.read(16)) != 0x0aff) return Err(Error::InvalidData());
    const auto     size = rstd_try(read_size(bits));
    ParsedMetadata parsed;
    auto&          metadata = parsed.image;
    metadata.header.width   = u32(size.width);
    metadata.header.height  = u32(size.height);
    if (rstd_try(bits.read(1))) {
        metadata.xyb = true;
    } else {
        rstd_try(read_image_fields(bits, parsed, work));
    }
    if (! rstd_try(bits.read(1))) {
        if (metadata.xyb && ! rstd_try(bits.read(1))) {
            for (auto& v : metadata.opsin.matrix) v = rstd_try(bits.read_f16());
            for (auto& v : metadata.opsin.biases) v = rstd_try(bits.read_f16());
            for (auto& v : metadata.opsin.quant_biases) v = rstd_try(bits.read_f16());
        }
        const auto mask = rstd_try(bits.read(3));
        for (unsigned shift = 1; shift <= 3; ++shift) {
            const auto i = usize(shift - 1);
            if (! (mask & (1u << (shift - 1)))) continue;
            parsed.weights[i]              = rstd_try(read_kernels(bits, shift, work));
            metadata.upsampling_weights[i] = parsed.weights[i].as_slice();
        }
    }

    auto& header = metadata.header;
    auto& color  = header.original_color;
    if (color.transfer_function == TransferFunction::Icc) {
        auto bytes   = rstd_try(read_icc(bits, work, max_icc_bytes));
        auto profile = licolor::icc::Profile::from_bytes(rstd::move(bytes), work.available_bytes());
        if (profile.is_err()) return Err(color_error(profile.unwrap_err()));
        const auto space = profile->view().header().color_space;
        if (space == licolor::icc::cmyk_space) {
            if (header.grayscale || metadata.xyb) return Err(Error::InvalidData());
            for (usize i {}; i < metadata.extra.len(); ++i) {
                const auto& channel = metadata.extra[i];
                if (channel.type != ExtraChannelType::Black) continue;
                if (header.black_channel.is_some()) return Err(Error::InvalidData());
                header.black_channel = Some(i);
                header.black_is_wide = channel.pixel_format() == licolor::PixelFormat::Gray16;
            }
            if (header.black_channel.is_none()) return Err(Error::InvalidData());
        } else {
            if (space != licolor::icc::rgb_space && space != licolor::icc::gray_space)
                return Err(Error::Unsupported());
            if (header.grayscale != (space == licolor::icc::gray_space))
                return Err(Error::InvalidData());
        }
        color.rendering_intent = static_cast<licolor::RenderingIntent>(
            profile->view().header().rendering_intent.to_primitive());
        parsed.profile = Some(profile.unwrap());
    }
    header.transfer_function = color.transfer_function;
    header.gamma             = color.gamma;
    if (color.transfer_function != TransferFunction::Icc && header.transfer_curve().is_none())
        return Err(Error::InvalidData());
    if (metadata.xyb && (color.transfer_function == TransferFunction::Icc ||
                         (header.grayscale && color.white_point != licolor::Chromaticity::d65()))) {
        if (color.transfer_function != TransferFunction::Icc)
            rstd_try(structured_encoding(header, licolor::TransferCurve::linear()));
        header.uses_original_color = false;
        header.transfer_function   = TransferFunction::Linear;
        header.gamma               = u32();
    }
    rstd_try(bits.align());
    rstd_try(prepare_opsin(metadata));
    return Ok(rstd::move(parsed));
}

auto read_frame(Bits& bits, const Metadata& metadata, Workspace& work, bool preview)
    -> JxlResult<Frame> {
    auto frame     = rstd_try(read_frame_fields(bits, metadata, work, preview));
    frame.sections = rstd_try(read_sections(bits, frame.grid.section_count(), work));
    return Ok(rstd::move(frame));
}
} // namespace lijxl
