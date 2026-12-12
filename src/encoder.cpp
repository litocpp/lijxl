module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :container;
import :encode_bits;
import :icc;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
auto distance_from_quality(f32 quality) -> JxlResult<f32> {
    const auto q = quality.to_primitive();
    if (! (q >= 0 && q <= 100)) return Err(Error::InvalidData());
    if (q == 100) return Ok(f32());
    return Ok(f32(q >= 30 ? 0.1f + (100 - q) * 0.09f : (53.0f / 3000 * q - 1.15f) * q + 25));
}

namespace
{
auto write_color(auto& bits, const ColorDescription& color, bool grayscale) -> JxlResult<empty> {
    using Primaries   = licolor::RgbPrimaries;
    using Point       = licolor::Chromaticity;
    const auto intent = static_cast<unsigned>(color.rendering_intent);
    const bool gamma  = color.transfer_function == TransferFunction::Gamma;
    if (intent > 3 || (! gamma && color.gamma != u32())) return Err(Error::InvalidData());
    const bool defaults = ! grayscale && color.white_point == Point::d65() &&
                          color.primaries == ColorDescription::srgb_primaries &&
                          color.transfer_function == TransferFunction::Srgb && intent == 1;
    bits.write(1, defaults);
    if (defaults) return Ok(empty {});
    const bool embedded = color.transfer_function == TransferFunction::Icc;
    bits.write(1, embedded);
    bits.write(2, grayscale);
    if (embedded) return Ok(empty {});
    const auto point = [&](Point xy) -> JxlResult<empty> {
        for (const auto v : { xy.x, xy.y }) {
            const auto rounded = (v * f64(1000000)).round();
            if (! rounded.is_finite() || rounded < f64(-2097152) || rounded > f64(2097151))
                return Err(Error::InvalidData());
            const auto n = rounded.as_cast<i32>().to_primitive();
            rstd_try(write_field(bits, chromaticity_fields, unsigned(n < 0 ? -2 * n - 1 : 2 * n)));
        }
        return Ok(empty {});
    };
    const auto white = color.white_point == Point::d65()            ? 1u
                       : color.white_point == Point::equal_energy() ? 10u
                       : color.white_point == Point::dci()          ? 11u
                                                                    : 2u;
    rstd_try(write_field(bits, enum_fields, white));
    if (white == 2) rstd_try(point(color.white_point));
    if (! grayscale) {
        const auto& p    = color.primaries;
        const auto  type = p == ColorDescription::srgb_primaries ? 1u
                           : p == Primaries::rec2020()           ? 9u
                           : p == Primaries::p3()                ? 11u
                                                                 : 2u;
        rstd_try(write_field(bits, enum_fields, type));
        if (type == 2) {
            rstd_try(point(p.red));
            rstd_try(point(p.green));
            rstd_try(point(p.blue));
        }
    }
    bits.write(1, gamma);
    if (gamma) {
        Header header;
        header.transfer_function = TransferFunction::Gamma;
        header.gamma             = color.gamma;
        if (header.transfer_curve().is_none()) return Err(Error::InvalidData());
        bits.write(24, color.gamma.to_primitive());
    } else {
        unsigned code {};
        for (const auto& entry : transfer_codes)
            if (entry.function == color.transfer_function) code = entry.code;
        if (! code) return Err(Error::InvalidData());
        rstd_try(write_field(bits, enum_fields, code));
    }
    return write_field(bits, enum_fields, intent);
}

using Format = licolor::PixelFormat;
bool cmyk(Format f) {
    return f == Format::Cmyk8 || f == Format::Cmyk16;
}

bool cmyk(EncoderFormat f) {
    auto integer = f.integer_format();
    return integer.is_some() && cmyk(*integer);
}

auto write_name(auto& bits, slice<u8> name) -> JxlResult<empty> {
    if (name.len() > usize(1071)) return Err(Error::InvalidData());
    rstd_try(write_field(bits, name_fields, static_cast<unsigned>(name.len().to_primitive())));
    for (auto b : name) bits.write(8, b.to_primitive());
    return Ok(empty {});
}

void write_depth(auto& bits, unsigned depth, unsigned exponent = 0) {
    bits.write(1, exponent != 0);
    if (exponent) {
        bits.write(2, depth == 16 ? 1 : 0);
        bits.write(4, exponent - 1);
    } else {
        bits.write(2, depth == 16 ? 3 : 0);
        if (depth == 16) bits.write(6, 15);
    }
}

auto write_extra(auto& bits, const ExtraChannelInfo& channel) -> JxlResult<empty> {
    const auto type = static_cast<unsigned>(channel.type);
    if ((type > 6 && type != 16) || channel.dim_shift > u8(3)) return Err(Error::InvalidData());

    if (channel.alpha_premultiplied && channel.type != ExtraChannelType::Alpha)
        return Err(Error::InvalidData());
    const bool simple = ! type && channel.bits_per_sample == u8(8) && channel.dim_shift == u8() &&
                        channel.name.is_empty() && ! channel.alpha_premultiplied;
    bits.write(1, simple);
    if (simple) return Ok(empty {});
    rstd_try(write_field(bits, enum_fields, type));
    write_depth(bits,
                channel.bits_per_sample.to_primitive(),
                channel.exponent_bits_per_sample.to_primitive());
    rstd_try(write_field(bits, shift_fields, channel.dim_shift.to_primitive()));
    rstd_try(write_name(bits, channel.name.as_slice()));
    if (channel.type == ExtraChannelType::Alpha) bits.write(1, channel.alpha_premultiplied);
    if (channel.type == ExtraChannelType::SpotColor)
        for (auto v : channel.spot_color) {
            auto half = licolor::encode_f16(v).to_primitive();
            if ((half & 0x7c00u) == 0x7c00u) return Err(Error::InvalidData());
            bits.write(16, half);
        }
    if (channel.type == ExtraChannelType::Cfa)
        rstd_try(write_field(bits, cfa_fields, channel.cfa_channel.to_primitive()));
    return Ok(empty {});
}

auto write_icc(auto& bits, slice<u8> bytes) -> JxlResult<empty> {
    Histogram  counts {};
    const auto size = icc_residuals(bytes, [&](unsigned v) {
        ++counts[usize(symbol_width(v))];
    });
    if (size > (1u << 28)) return Err(Error::LimitExceeded());
    bits.write(2, 3);
    bits.write(12, size);
    for (auto n = size >> 12; n; n >>= 8) {
        bits.write(1, 1);
        bits.write(8, n);
    }
    bits.write(1, 0);
    Prefix code;
    code.build(counts.as_slice());
    write_single_code(bits, code);
    icc_residuals(bytes, [&](unsigned v) {
        emit_uint(bits, code, v);
    });
    return Ok(empty {});
}

struct Layout {
    u32                    width, height;
    EncoderFormat          format;
    Option<Animation>      animation;
    Option<PreviewInfo>    preview;
    unsigned               extras;
    bool                   wide;
    unsigned               alpha_mask {};
    Option<VarDctSettings> vardct {};
};

auto configure_vardct(const EncoderConfig& config, const VarDctOptions& params, Layout& layout)
    -> JxlResult<empty> {
    if (unsigned(params.distance.is_some()) + unsigned(params.quality.is_some()) +
                unsigned(params.target_bytes.is_some()) >
            1 ||
        params.effort < VarDctEffort::Fast || params.effort > VarDctEffort::Best ||
        params.progressive < ProgressiveMode::None ||
        params.progressive > ProgressiveMode::Quantized || params.epf_iters > 3)
        return Err(Error::InvalidData());
    VarDctSettings settings;
    settings.target    = params.target_bytes.is_some();
    settings.gaborish  = params.gaborish;
    settings.epf_iters = params.epf_iters;
    settings.effort    = params.effort;
    for (usize i {}; i < params.noise.len(); ++i) {
        const auto value = params.noise[i].to_primitive();
        if (! (value >= 0 && value < 1)) return Err(Error::InvalidData());
        settings.noise[i] = static_cast<unsigned>(value * 1024);
    }
    const auto d = params.quality.is_some()
                       ? rstd_try(distance_from_quality(*params.quality)).to_primitive()
                   : params.distance.is_some() ? params.distance->to_primitive()
                                               : 1.0f;
    if (! (d >= 0 && d <= 25)) return Err(Error::InvalidData());
    if (! d) {
        if (settings.gaborish || settings.epf_iters || settings.has_noise() ||
            params.progressive != ProgressiveMode::None)
            return Err(Error::InvalidData());
        return Ok(empty {});
    }
    settings.distance = rstd::cmp::max(0.05f, d);
    if (settings.effort != VarDctEffort::Fast) {
        settings.x_scale = 3 + unsigned(d > 2.5f) + unsigned(d > 5.5f) + unsigned(d > 9.5f);
        settings.b_scale = 4;
    }
    const auto& color = config.color;
    settings.linear   = color.transfer_function == TransferFunction::Linear;
    if ((! settings.linear && color.transfer_function != TransferFunction::Srgb) ||
        color.white_point != licolor::Chromaticity::d65() ||
        color.primaries != ColorDescription::srgb_primaries || config.icc.is_some() ||
        config.format.integer_format().is_none() ||
        (settings.target && (config.animation.is_some() || config.preview.is_some())))
        return Err(Error::Unsupported());
    auto& passes = settings.passes;
    if (params.progressive == ProgressiveMode::Spectral) {
        passes.count    = 3;
        passes.by_shift = { 2u, 1u, 0u };
    } else if (params.progressive == ProgressiveMode::Quantized) {
        passes.count           = 2;
        passes.shifts[usize()] = 1;
        passes.by_shift        = { 1u, 0u, 0u };
    }
    layout.vardct = Some(settings);
    return Ok(empty {});
}

void write_passes(auto& bits, const Passes& passes) {
    bits.write(2, passes.count - 1);
    if (passes.count == 1) return;
    bits.write(2, passes.count - 1);
    for (unsigned i = 0; i + 1 < passes.count; ++i) bits.write(2, passes.shifts[usize(i)]);
    for (unsigned i = passes.count - 1; i; --i) bits.write(2, i);
    for (unsigned i = passes.count - 1; i; --i) bits.write(2, passes.by_shift[usize(i)]);
}

auto write_header(auto& bits, const EncoderConfig& config, const Layout& layout)
    -> JxlResult<empty> {
    const auto pixel = layout.format.layout();
    const bool gray  = pixel.channels <= usize(2);
    bits.write(16, 0x0aff);
    bits.write(1, 0);
    rstd_try(write_field(bits, dimension_fields, layout.height.to_primitive()));
    bits.write(3, 0);
    rstd_try(write_field(bits, dimension_fields, layout.width.to_primitive()));
    bits.write(1, 0);
    const bool more =
        layout.animation.is_some() || layout.preview.is_some() || config.orientation != u8(1);
    bits.write(1, more);
    if (more) {
        bits.write(3, config.orientation.to_primitive() - 1);
        bits.write(1, 0);
        bits.write(1, layout.preview.is_some());
        if (layout.preview.is_some()) {
            bits.write(1, 0);
            rstd_try(write_field(bits, preview_fields, layout.preview->height.to_primitive()));
            bits.write(3, 0);
            rstd_try(write_field(bits, preview_fields, layout.preview->width.to_primitive()));
        }
        bits.write(1, layout.animation.is_some());
        if (layout.animation.is_some()) {
            const auto& a = *layout.animation;
            rstd_try(
                write_field(bits, numerator_fields, a.ticks_per_second_numerator.to_primitive()));
            rstd_try(write_field(
                bits, denominator_fields, a.ticks_per_second_denominator.to_primitive()));
            rstd_try(write_field(bits, loops_fields, a.loops.to_primitive()));
            bits.write(1, a.have_timecodes);
        }
    }
    const bool wide = pixel.bytes_per_sample == usize(2);
    write_depth(bits,
                static_cast<unsigned>(pixel.bytes_per_sample.to_primitive() * 8),
                layout.format.integer_format().is_some() ? 0u
                : wide                                   ? 5u
                                                         : 8u);
    bits.write(1, ! layout.wide);
    rstd_try(write_field(bits, extra_count_fields, layout.extras));
    if (pixel.has_alpha || cmyk(layout.format)) {
        ExtraChannelInfo implicit;
        implicit.type = pixel.has_alpha ? ExtraChannelType::Alpha : ExtraChannelType::Black;
        implicit.bits_per_sample     = u8(wide ? 16 : 8);
        implicit.alpha_premultiplied = config.alpha_premultiplied;
        rstd_try(write_extra(bits, implicit));
    }
    for (const auto& extra : config.extra_channels) rstd_try(write_extra(bits, extra));
    bits.write(1, layout.vardct.is_some());
    auto color = config.color;
    if (config.icc.is_some()) color.transfer_function = TransferFunction::Icc;
    rstd_try(write_color(bits, color, gray));
    if (more) bits.write(1, 1);
    bits.write(2, 0);
    bits.write(1, 1);
    if (config.icc.is_some()) rstd_try(write_icc(bits, config.icc->bytes()));
    return Ok(empty {});
}

auto write_blend(auto& bits, BlendInfo blend, const Layout& layout, bool partial)
    -> JxlResult<empty> {
    if (blend.mode > 4 || blend.source > 3) return Err(Error::InvalidData());
    rstd_try(write_field(bits, blend_fields, blend.mode));
    const bool weighted = layout.extras && (blend.mode == 2 || blend.mode == 3);
    if (weighted) {
        if (blend.alpha >= layout.extras || blend.alpha > 10 ||
            ! (layout.alpha_mask & (1u << blend.alpha)))
            return Err(Error::InvalidData());
        rstd_try(write_field(bits, blend_alpha_fields, blend.alpha));
    } else if (blend.alpha)
        return Err(Error::InvalidData());
    if (weighted || blend.mode == 4)
        bits.write(1, blend.clamp);
    else if (blend.clamp)
        return Err(Error::InvalidData());
    if (partial || blend.mode)
        bits.write(2, blend.source);
    else if (blend.source)
        return Err(Error::InvalidData());
    return Ok(empty {});
}

auto write_frame_header(auto&               bits,
                        const Layout&       layout,
                        u32                 width,
                        u32                 height,
                        const FrameOptions& f,
                        bool                last,
                        bool                preview) -> JxlResult<empty> {
    const bool ref  = f.reference_only;
    const bool crop = ! preview && (f.x || f.y || width != layout.width || height != layout.height);
    const bool partial =
        crop && (f.x > 0 || f.y > 0 ||
                 rstd::int64_t(f.x) + width.to_primitive() < layout.width.to_primitive() ||
                 rstd::int64_t(f.y) + height.to_primitive() < layout.height.to_primitive());
    if (f.save_as > 3 ||
        (! f.extra_blend.is_empty() && f.extra_blend.len() != usize(layout.extras)))
        return Err(Error::InvalidData());
    if (ref && (f.x || f.y || f.duration != u32() || f.timecode != u32() || f.blend.mode ||
                f.blend.alpha || f.blend.source || f.blend.clamp || ! f.extra_blend.is_empty() ||
                (partial && ! f.save_before_color)))
        return Err(Error::InvalidData());
    if (f.duration != u32() && layout.animation.is_none()) return Err(Error::InvalidData());
    if (f.timecode != u32() && (layout.animation.is_none() || ! layout.animation->have_timecodes))
        return Err(Error::InvalidData());
    bits.write(1, 0);
    bits.write(2, ref ? 2 : 0);
    const auto& vd = layout.vardct;
    bits.write(1, vd.is_none());
    if (vd.is_some()) {
        bits.write(2, 2);
        bits.write(8, 128 + unsigned(vd->has_noise()) - 17); // Skip adaptive DC smoothing.
    } else {
        if (f.patches.is_empty())
            bits.write(2, 0);
        else {
            bits.write(2, 1);
            bits.write(4, 1);
        }
        bits.write(1, 0); // YCbCr.
    }
    for (unsigned i = 0; i <= layout.extras; ++i) bits.write(2, 0);
    if (vd.is_some()) {
        bits.write(3, vd->x_scale);
        bits.write(3, vd->b_scale);
    } else
        bits.write(2, 1); // 256-pixel groups.
    if (! ref) write_passes(bits, vd.is_some() ? vd->passes : Passes {});
    bits.write(1, crop);
    if (crop) {
        if (! ref) {
            rstd_try(write_field(bits, layer_size_fields, packed(f.x)));
            rstd_try(write_field(bits, layer_size_fields, packed(f.y)));
        }
        rstd_try(write_field(bits, layer_size_fields, width.to_primitive()));
        rstd_try(write_field(bits, layer_size_fields, height.to_primitive()));
    }
    if (! ref) {
        rstd_try(write_blend(bits, f.blend, layout, partial));
        for (unsigned i = 0; i < layout.extras; ++i) {
            const BlendInfo blend =
                f.extra_blend.is_empty() ? BlendInfo {} : f.extra_blend[usize(i)];
            rstd_try(write_blend(bits, blend, layout, partial));
        }
        if (layout.animation.is_some()) {
            rstd_try(write_field(bits, duration_fields, f.duration.to_primitive()));
            if (layout.animation->have_timecodes) bits.write(32, f.timecode.to_primitive());
        }
        bits.write(1, last);
    }
    if (! last) bits.write(2, f.save_as);
    const bool save = ! last && (f.duration == u32() || f.save_as);
    if (ref || (save && ! f.blend.mode && ! partial))
        bits.write(1, f.save_before_color);
    else if (f.save_before_color)
        return Err(Error::InvalidData());
    rstd_try(write_name(bits, f.name));
    bits.write(1, 0);
    const bool gab = vd.is_some() && vd->gaborish;
    bits.write(1, gab);
    if (gab) bits.write(1, 0);
    const auto epf = vd.is_some() ? vd->epf_iters : 0u;
    bits.write(2, epf);
    if (epf) bits.write(3, 0);
    bits.write(4, 0); // Filter and frame extensions.
    bits.write(1, 0); // Ordered sections.
    return Ok(empty {});
}

struct Packet {
    EncodedImage header, body;
    usize        offset {};
};

} // namespace

auto encode_color_encoding(const GainMapColor& color, usize limit, SharedAllocator allocator)
    -> JxlResult<EncodedImage> {
    return encode_bits(
        [&](auto& bits) {
            return write_color(bits, color.description(), color.grayscale());
        },
        rstd::min(limit, usize(255)),
        rstd::move(allocator));
}

struct EncoderState {
    Layout                layout;
    EncodeOptions         options;
    Workspace             work;
    SharedAllocator       allocator;
    Buffer<ChannelLayout> channels;
    EncodedImage          metadata, boxes;
    Buffer<Packet>        frames;
    Option<EncodedImage>  last_header {};
    usize                 stream_size {};
    bool                  level10 {};
    struct Reference {
        unsigned width {}, height {};
        bool     before_color {};
    };
    array<Reference, 4> references {};

    auto validate_references(const FrameOptions& frame, unsigned width, unsigned height) const
        -> JxlResult<empty> {
        const auto max_refs = 1024 + rstd::uint64_t(width) * height / 4;
        if (frame.patches.len().to_primitive() >
                rstd::min(max_refs, max_refs * 16 / (layout.extras + 1)) ||
            frame.patches.len() > usize(0xffffffffu))
            return Err(Error::LimitExceeded());
        for (auto patch : frame.patches) {
            if (patch.source >= 4 || ! patch.width || ! patch.height)
                return Err(Error::InvalidData());
            const auto from = references[usize(patch.source)];
            if (! from.before_color || patch.width > from.width || patch.height > from.height ||
                patch.sx > from.width - patch.width || patch.sy > from.height - patch.height ||
                patch.width > width || patch.height > height || patch.x > width - patch.width ||
                patch.y > height - patch.height)
                return Err(Error::InvalidData());
        }
        if (frame.reference_only) return Ok(empty {});
        bool composite = frame.x || frame.y || frame.blend.mode ||
                         width != layout.width.to_primitive() ||
                         height != layout.height.to_primitive();
        for (const auto& blend : frame.extra_blend) composite |= blend.mode != 0;
        if (composite) {
            const auto valid = [&](unsigned slot) {
                if (slot >= 4) return false;
                const auto source = references[usize(slot)];
                return ! source.before_color &&
                       (! source.width || (source.width >= layout.width.to_primitive() &&
                                           source.height >= layout.height.to_primitive()));
            };
            if (! valid(frame.blend.source)) return Err(Error::InvalidData());
            for (const auto& blend : frame.extra_blend)
                if (! valid(blend.source)) return Err(Error::InvalidData());
        }
        return Ok(empty {});
    }

    auto prefix() const -> FilePrefix {
        return { level10, options.container, boxes.as_slice(), metadata.as_slice() };
    }

    auto add(licolor::PixelView        pixels,
             const FrameOptions&       frame,
             slice<licolor::PixelView> extra,
             bool                      preview) -> JxlResult<empty> {
        const auto format = layout.format.integer_format();
        if (format.is_none() || pixels.validate().is_err() || pixels.format != *format ||
            extra.len() != channels.len())
            return Err(Error::InvalidData());
        for (usize i {}; i < extra.len(); ++i) {
            const auto dim = [&](u32 n) {
                return u32(1 + ((n.to_primitive() - 1) >> channels[i].shift));
            };
            const auto& p = extra[i];
            if (p.validate().is_err() || p.format != channels[i].format ||
                p.width != dim(pixels.width) || p.height != dim(pixels.height))
                return Err(Error::InvalidData());
        }
        return append({ pixels.width,
                        pixels.height,
                        pixels,
                        extra,
                        channels.as_slice(),
                        frame.patches,
                        layout.extras },
                      frame,
                      preview);
    }

    template<typename T>
    auto floating(FloatingView<T> view, const FrameOptions& frame, bool preview)
        -> JxlResult<empty> {
        const auto shape      = layout.format.layout();
        const auto components = shape.channels + usize(layout.extras);
        if (layout.format.integer_format().is_some() ||
            shape.bytes_per_sample != usize(sizeof(T)) || view.width == u32() ||
            view.height == u32())
            return Err(Error::InvalidData());
        const auto area = rstd::uint64_t(view.width.to_primitive()) * view.height.to_primitive();
        if (area > usize::MAX.to_primitive() / components.to_primitive() ||
            usize(area) * components != view.samples.len())
            return Err(Error::InvalidData());
        RasterInput input { .width      = view.width,
                            .height     = view.height,
                            .patches    = frame.patches,
                            .extras     = layout.extras,
                            .components = static_cast<unsigned>(components.to_primitive()) };
        if constexpr (rstd::mtp::same_as<T, f32>)
            input.single = view.samples;
        else
            input.half = view.samples;
        return append(input, frame, preview);
    }

    auto append(const RasterInput& pixels, const FrameOptions& frame, bool preview)
        -> JxlResult<empty> {
        if (preview != (layout.preview.is_some() && frames.is_empty()))
            return Err(Error::InvalidState());
        if (frames.len() >= options.max_frames) return Err(Error::LimitExceeded());
        if (preview &&
            (pixels.width != layout.preview->width || pixels.height != layout.preview->height))
            return Err(Error::InvalidData());
        if (pixels.width > u32(1u << 30) || pixels.height > u32(1u << 30))
            return Err(Error::LimitExceeded());
        rstd_try(
            validate_references(frame, pixels.width.to_primitive(), pixels.height.to_primitive()));
        auto vd = layout.vardct;
        if (vd.is_some()) {
            if (! pixels.patches.is_empty()) return Err(Error::Unsupported());
            if (vd->target && (! frames.is_empty() || frame.save_as || frame.reference_only ||
                               frame.save_before_color))
                return Err(Error::InvalidState());
            if (frame.reference_only) vd->passes = Passes {};
        }
        const auto header = [&](bool final) {
            return encode_bits(
                [&](auto& bits) {
                    return write_frame_header(
                        bits, layout, pixels.width, pixels.height, frame, final, preview);
                },
                options.max_output_bytes,
                allocator.clone());
        };
        auto                 regular = rstd_try(header(preview));
        Option<EncodedImage> final;
        if (! preview && ! frame.reference_only && ! frame.save_as && ! frame.save_before_color)
            final = Some(rstd_try(header(true)));
        const auto head_size = final.is_some() ? final->len() : regular.len();
        auto       file      = prefix();
        file.level10 |=
            pixels.width > u32(1u << 18) || pixels.height > u32(1u << 18) ||
            rstd::uint64_t(pixels.width.to_primitive()) * pixels.height.to_primitive() > (1u << 28);
        const auto limit = options.max_output_bytes;
        if (stream_size > limit || head_size > limit - stream_size)
            return Err(Error::LimitExceeded());
        const auto available = limit - stream_size - head_size;
        // A complete first frame can transfer its buffer to finish without copying.
        FilePrefix preamble;
        if (frames.is_empty() && final.is_some()) {
            preamble              = file;
            preamble.first_header = final->as_slice();
        }
        usize offset {};
        auto  body = vd.is_some()
                         ? rstd_try(encode_vardct(
                               pixels, *vd, available, work, allocator.clone(), preamble, offset))
                         : rstd_try(encode_modular(pixels,
                                                   options.effort,
                                                   available,
                                                   work,
                                                   allocator.clone(),
                                                   preamble,
                                                   offset));
        const auto length = body.len() - offset;
        rstd_try(file.size(stream_size + head_size + length, limit));
        if (regular.len() > usize::MAX - stream_size - length) return Err(Error::LimitExceeded());
        if (frames.len() == frames.capacity()) {
            const auto n = rstd::min(options.max_frames - frames.len(),
                                     rstd::cmp::max(usize(1), frames.len()));
            rstd_try(work.grow(frames, n));
        }
        level10 = file.level10;
        stream_size += regular.len() + length;
        frames.push(Packet { rstd::move(regular), rstd::move(body), offset });
        last_header = rstd::move(final);
        if (! preview && (frame.duration == u32() || frame.save_as)) {
            const bool raw                   = frame.save_before_color || frame.reference_only;
            references[usize(frame.save_as)] = {
                raw ? pixels.width.to_primitive() : layout.width.to_primitive(),
                raw ? pixels.height.to_primitive() : layout.height.to_primitive(),
                frame.save_before_color
            };
        }
        return Ok(empty {});
    }
};

Encoder::Encoder(Storage state) noexcept: state_(Some(rstd::move(state))) {
}
Encoder::Encoder(Encoder&& other) noexcept: state_(other.state_.take()) {
}
auto Encoder::operator=(Encoder&& other) noexcept -> Encoder& {
    if (this != &other) state_ = other.state_.take();
    return *this;
}
Encoder::~Encoder() = default;

auto Encoder::create(const EncoderConfig& config, EncodeOptions options, SharedAllocator allocator)
    -> JxlResult<Encoder> {
    if (config.width == u32() || config.height == u32() || config.orientation < u8(1) ||
        config.orientation > u8(8))
        return Err(Error::InvalidData());
    if (options.effort != LosslessEffort::Fast && options.effort != LosslessEffort::Balanced &&
        options.effort != LosslessEffort::Best)
        return Err(Error::InvalidData());
    const auto width = config.width.to_primitive(), height = config.height.to_primitive();
    const auto area = rstd::uint64_t(width) * height;
    if (width > (1u << 30) || height > (1u << 30) || area > (rstd::uint64_t(1) << 40))
        return Err(Error::LimitExceeded());
    if (config.preview.is_some() &&
        (config.preview->width == u32() || config.preview->height == u32() ||
         config.preview->width > config.width || config.preview->height > config.height))
        return Err(Error::InvalidData());
    const auto pixel = config.format.layout();
    if (pixel.channels == usize()) return Err(Error::InvalidData());
    const bool black = cmyk(config.format);
    if (! pixel.has_alpha && config.alpha_premultiplied) return Err(Error::InvalidData());
    if (config.extra_channels.len() > usize(256 - unsigned(pixel.has_alpha || black)))
        return Err(Error::LimitExceeded());
    const auto count = static_cast<unsigned>(config.extra_channels.len().to_primitive()) +
                       unsigned(pixel.has_alpha || black);
    Layout     layout { config.width,
                        config.height,
                        config.format,
                        config.animation,
                        config.preview,
                        count,
                        pixel.bytes_per_sample > usize(1),
                        unsigned(pixel.has_alpha) };
    if (options.vardct.is_some()) {
        rstd_try(configure_vardct(config, *options.vardct, layout));
        if (options.vardct->target_bytes.is_some())
            options.max_output_bytes =
                rstd::min(options.max_output_bytes, *options.vardct->target_bytes);
    }
    bool level10 =
        black || width > (1u << 18) || height > (1u << 18) || area > (1u << 28) || count > 4;
    if (config.icc.is_some()) {
        const auto size = config.icc->bytes().len();
        if (size < usize(132)) return Err(Error::InvalidData());
        if (size > usize(1u << 28)) return Err(Error::LimitExceeded());
        const auto space = black                        ? licolor::icc::cmyk_space
                           : pixel.channels <= usize(2) ? licolor::icc::gray_space
                                                        : licolor::icc::rgb_space;
        if (config.icc->header().color_space != space) return Err(Error::InvalidData());
        if (size > usize(1u << 22)) level10 = true;
    } else if (black)
        return Err(Error::Unsupported());
    else if (config.color.transfer_function == TransferFunction::Icc)
        return Err(Error::InvalidData());

    auto     work     = rstd_try(Workspace::create(options.max_working_bytes, allocator.clone()));
    auto     channels = rstd_try(work.reserve<ChannelLayout>(config.extra_channels.len()));
    unsigned idx      = unsigned(pixel.has_alpha || black);
    for (const auto& c : config.extra_channels) {
        if (config.format.integer_format().is_none()) {
            const bool half = pixel.bytes_per_sample == usize(2);
            if (c.dim_shift != u8() || c.bits_per_sample != u8(half ? 16 : 32) ||
                c.exponent_bits_per_sample != u8(half ? 5 : 8))
                return Err(Error::Unsupported());
        } else if (c.exponent_bits_per_sample != u8() ||
                   (c.bits_per_sample != u8(8) && c.bits_per_sample != u8(16)))
            return Err(Error::Unsupported());
        if (c.type == ExtraChannelType::Black) {
            if (black) return Err(Error::InvalidData());
            level10 = true;
        }
        if (c.type == ExtraChannelType::Alpha && idx < 11) layout.alpha_mask |= 1u << idx;
        ++idx;
        if (c.bits_per_sample > u8(8)) layout.wide = true;
        channels.push(ChannelLayout { c.pixel_format(), c.dim_shift.to_primitive() });
    }
    auto         metadata = rstd_try(encode_bits(
        [&](auto& bits) {
            return write_header(bits, config, layout);
        },
        options.max_output_bytes,
        allocator.clone()));
    const auto   size     = metadata.len();
    auto         packets  = rstd_try(work.reserve<Packet>(usize()));
    EncoderState state { layout,
                         options,
                         rstd::move(work),
                         allocator.clone(),
                         rstd::move(channels),
                         rstd::move(metadata),
                         EncodedImage(allocator.clone()),
                         rstd::move(packets),
                         {},
                         size,
                         level10 || layout.wide };
    rstd_try(state.prefix().size(size, options.max_output_bytes));
    auto storage = Storage::try_make_in(rstd::move(allocator), rstd::move(state));
    if (storage.is_err()) return Err(Error::Allocation());
    return Ok(Encoder(storage.unwrap()));
}

auto Encoder::add_box(slice<u8> type, slice<u8> payload) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto& s = **state_;
    if (s.layout.vardct.is_some() && s.layout.vardct->target && ! s.frames.is_empty())
        return Err(Error::InvalidState());
    rstd_try(validate_metadata_box(type, payload));
    const auto header = box_header_size(payload.len());
    if (payload.len() > usize::MAX - header - s.boxes.len()) return Err(Error::LimitExceeded());
    const auto n    = header + payload.len();
    auto       size = s.stream_size;
    if (s.last_header.is_some())
        size = size - s.frames[s.frames.len() - usize(1)].header.len() + s.last_header->len();
    auto preamble      = s.prefix();
    preamble.container = true;
    const auto current = rstd_try(preamble.size(size, s.options.max_output_bytes));
    if (n > s.options.max_output_bytes - current) return Err(Error::LimitExceeded());
    if (s.boxes.try_reserve_exact(n).is_err()) return Err(Error::Allocation());
    write_box_header(s.boxes, type, payload.len());
    s.boxes.extend_from_slice(payload);
    return Ok(empty {});
}

auto Encoder::add_preview(licolor::PixelView        pixels,
                          slice<licolor::PixelView> extra) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->add(pixels, {}, extra, true);
}

auto Encoder::add_frame(licolor::PixelView        pixels,
                        FrameOptions              frame,
                        slice<licolor::PixelView> extra) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->add(pixels, frame, extra, false);
}

auto Encoder::add_preview_f16(FloatingView<u16> pixels) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->floating(pixels, {}, true);
}

auto Encoder::add_frame_f16(FloatingView<u16> pixels, FrameOptions frame) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->floating(pixels, frame, false);
}

auto Encoder::add_preview_f32(FloatingView<f32> pixels) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->floating(pixels, {}, true);
}

auto Encoder::add_frame_f32(FloatingView<f32> pixels, FrameOptions frame) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->floating(pixels, frame, false);
}

auto Encoder::frame_count() const noexcept -> usize {
    if (state_.is_none() || (*state_)->frames.is_empty()) return {};
    return (*state_)->frames.len() - usize(unsigned((*state_)->layout.preview.is_some()));
}

auto Encoder::finish() & -> JxlResult<EncodedImage> {
    if (state_.is_none() || (*state_)->last_header.is_none()) return Err(Error::InvalidState());
    auto&      s        = **state_;
    const auto last     = s.frames.len() - usize(1);
    const auto size     = s.stream_size - s.frames[last].header.len() + s.last_header->len();
    const auto preamble = s.prefix();
    const auto total    = rstd_try(preamble.size(size, s.options.max_output_bytes));
    if (last == usize() && s.frames[last].body.len() == total) {
        auto bytes = rstd::move(s.frames[last].body);
        state_     = None();
        return Ok(rstd::move(bytes));
    }
    EncodedImage result(s.allocator.clone());
    if (result.try_reserve_exact(total).is_err()) return Err(Error::Allocation());
    preamble.write(result, size);
    for (usize i {}; i < s.frames.len(); ++i) {
        const auto& packet = s.frames[i];
        result.extend_from_slice(i == last ? s.last_header->as_slice() : packet.header.as_slice());
        result.extend_from_slice(
            packet.body.as_slice().subslice(packet.offset, packet.body.len() - packet.offset));
    }
    state_ = None();
    return Ok(rstd::move(result));
}

auto encode(licolor::PixelView input, EncodeOptions options, SharedAllocator allocator)
    -> JxlResult<EncodedImage> {
    if (cmyk(input.format)) return Err(Error::Unsupported());
    if (input.validate().is_err()) return Err(Error::InvalidData());
    auto encoder = rstd_try(Encoder::create(
        { input.width, input.height, input.format }, options, rstd::move(allocator)));
    rstd_try(encoder.add_frame(input));
    return encoder.finish();
}
} // namespace lijxl
