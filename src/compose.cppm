module;
#include <rstd/macro.hpp>
module lijxl:compose;
import lijxl;
import :common;
import :entropy;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
enum PatchMode : unsigned
{
    Keep,
    Replace,
    Add,
    Multiply,
    Above,
    Below,
    AddAbove,
    AddBelow
};

auto frame_blend(Blend blend) -> JxlResult<Blend> {
    constexpr array<unsigned, 5> modes { Replace, Add, Above, AddAbove, Multiply };
    if (usize(blend.mode) >= modes.len()) return Err(Error::InvalidData());
    blend.mode = modes[usize(blend.mode)];
    return Ok(blend);
}

auto clamp_sample(float value, bool clamp) -> float {
    return clamp ? f32(value).clamp(f32(0.0f), f32(1.0f)).to_primitive() : value;
}

struct Mixer {
    Blend rule;
    float low_alpha {}, high_alpha {}, alpha {};
    bool  premultiplied {};

    auto reversed() const -> bool { return rule.mode == Below || rule.mode == AddBelow; }

    auto sample(float background, float foreground, bool own_alpha = false) const -> float {
        if (reversed()) rstd::mem::swap(background, foreground);
        switch (rule.mode) {
        case Keep: return background;
        case Replace: return foreground;
        case Add: return background + foreground;
        case Multiply: return background * clamp_sample(foreground, rule.clamp);
        case AddAbove:
        case AddBelow: return own_alpha ? background : background + foreground * high_alpha;
        default:
            if (own_alpha) return alpha;
            if (premultiplied) return foreground + background * (1.0f - high_alpha);
            if (alpha <= 0.0f) return 0.0f;
            return (foreground * high_alpha + background * low_alpha * (1.0f - high_alpha)) *
                   (1.0f / alpha);
        }
    }
};

struct Compositor {
    const Metadata&  metadata;
    Blend            color;
    slice<Blend>     extra;
    mut_ref<float[]> scratch;

    void pixel(FilterPixel    background,
               auto           background_extra,
               const Surface& foreground,
               usize          from,
               Surface&       result,
               usize          to) const {
        auto mixer = [&](Blend rule) {
            Mixer m { rule };
            if (rule.mode >= Above) {
                const auto a = usize(rule.alpha);
                m.low_alpha  = background_extra(a);
                m.high_alpha = foreground.extra[a][from];
                if (m.reversed()) rstd::mem::swap(m.low_alpha, m.high_alpha);
                m.high_alpha    = clamp_sample(m.high_alpha, rule.clamp);
                m.alpha         = 1.0f - (1.0f - m.high_alpha) * (1.0f - m.low_alpha);
                m.premultiplied = metadata.extra[a].alpha_premultiplied;
            }
            return m;
        };
        // Any channel may use another channel's original alpha, including for in-place patches.
        for (usize i {}; i < extra.len(); ++i) {
            const auto m = mixer(extra[i]);
            scratch[i] =
                m.sample(background_extra(i), foreground.extra[i][from], usize(m.rule.alpha) == i);
        }
        auto mode = color;
        if (mode.mode >= Above && ! metadata.header.alpha)
            mode.mode = mode.mode >= AddAbove ? Add : Replace;
        const auto m  = mixer(mode);
        const auto fg = foreground.colors[from];
        for (usize c {}; c < usize(3); ++c) result.colors[to][c] = m.sample(background[c], fg[c]);
        if (mode.mode == Above || mode.mode == Below) scratch[usize(mode.alpha)] = m.alpha;
        for (usize i {}; i < extra.len(); ++i) result.extra[i][to] = scratch[i];
    }
};

enum PatchContext : unsigned
{
    ReferenceCount,
    ReferenceSlot,
    PatchSize,
    ReferencePosition,
    PatchPosition,
    PatchBlend,
    PatchOffset,
    PatchCount,
    AlphaChannel,
    Clamp,
    ContextCount
};

auto read_patch_blend(Bits& bits, EntropyReader& reader, usize channels) -> JxlResult<Blend> {
    Blend rule;
    rule.mode = rstd_try(reader.read(bits, PatchBlend));
    if (rule.mode > AddBelow) return Err(Error::InvalidData());
    if (rule.mode >= Above && channels > usize(1)) {
        rule.alpha = rstd_try(reader.read(bits, AlphaChannel));
        if (usize(rule.alpha) >= channels) return Err(Error::InvalidData());
    }
    if (rule.mode >= Multiply) rule.clamp = rstd_try(reader.read(bits, Clamp)) != 0;
    return Ok(rule);
}

auto grow_patches(auto& values, usize size, usize limit, Workspace& work) -> JxlResult<empty> {
    if (size <= values.capacity()) return Ok(empty {});
    const auto desired =
        rstd::cmp::max(size, rstd::min(limit, values.capacity().saturating_mul(usize(2))));
    return work.grow(values, desired - values.len());
}

auto create_canvas(unsigned width, unsigned height, usize channels, Workspace& work)
    -> JxlResult<Surface> {
    if (usize(width) > usize::MAX / usize(height)) return Err(Error::LimitExceeded());
    const auto area = usize(width) * usize(height);
    Surface    result;
    result.width  = width;
    result.height = height;
    result.colors = rstd_try(work.make<FilterPixel>(area));
    result.extra  = rstd_try(work.make<Buffer<float>>(channels));
    for (auto& channel : result.extra) channel = rstd_try(work.make<float>(area));
    return Ok(rstd::move(result));
}
} // namespace

auto read_patches(Bits& bits, const Frame& frame, FrameTarget& target, Workspace& work)
    -> JxlResult<empty> {
    const auto& header   = frame.metadata.header;
    const auto  channels = frame.metadata.extra.len();
    const auto  padded   = [&](unsigned size, unsigned shift) {
        const auto mask = (8u << shift) - 1;
        return frame.modular ? size : (size + mask) & ~mask;
    };
    const auto width     = padded(header.coded_width().to_primitive(), frame.chroma.hshift);
    const auto height    = padded(header.coded_height().to_primitive(), frame.chroma.vshift);
    const auto max_refs  = 1024 + rstd::uint64_t(width) * height / 4;
    const auto stride    = channels + usize(1);
    const auto max_count = rstd::min(max_refs * 4, max_refs * 16 / stride.to_primitive());
    const auto limit     = usize(static_cast<rstd::size_t>(
        rstd::min(max_count, rstd::uint64_t((usize::MAX / stride).to_primitive()))));
    auto       code      = rstd_try(EntropyCode::read(bits, ContextCount, work));
    // Six symbols per reference, two per placement and up to three per blend.
    const auto symbols =
        limit.saturating_mul(usize(8) + stride * usize(3)).saturating_add(usize(1));
    auto       reader = rstd_try(EntropyReader::begin(bits, code, work, symbols));
    const auto refs   = rstd_try(reader.read(bits, ReferenceCount));
    if (refs > max_refs || usize(refs) > limit) return Err(Error::InvalidData());
    auto positions = rstd_try(work.reserve<Patch>(usize(refs)));
    auto blends    = rstd_try(work.reserve<Blend>(usize(refs) * stride));
    for (unsigned ref = 0; ref < refs; ++ref) {
        Patch p;
        p.source = rstd_try(reader.read(bits, ReferenceSlot));
        if (usize(p.source) >= target.references.len()) return Err(Error::InvalidData());
        const auto& source = target.references[usize(p.source)];
        if (! source.before_color || ! source.width || source.extra.len() != channels)
            return Err(Error::InvalidData());
        p.sx         = rstd_try(reader.read(bits, ReferencePosition));
        p.sy         = rstd_try(reader.read(bits, ReferencePosition));
        const auto w = rstd_try(reader.read(bits, PatchSize));
        const auto h = rstd_try(reader.read(bits, PatchSize));
        if (w >= source.width || h >= source.height || w >= width || h >= height)
            return Err(Error::InvalidData());
        p.width  = w + 1;
        p.height = h + 1;
        if (p.sx > source.width - p.width || p.sy > source.height - p.height)
            return Err(Error::InvalidData());
        const auto count_minus_one = usize(rstd_try(reader.read(bits, PatchCount)));
        if (count_minus_one >= limit - positions.len()) return Err(Error::InvalidData());
        const auto end = positions.len() + count_minus_one + usize(1);
        rstd_try(grow_patches(positions, end, limit, work));
        rstd_try(grow_patches(blends, end * stride, limit * stride, work));
        p.x = rstd_try(reader.read(bits, PatchPosition));
        p.y = rstd_try(reader.read(bits, PatchPosition));
        for (;;) {
            if (p.x > width - p.width || p.y > height - p.height) return Err(Error::InvalidData());
            positions.push(Patch(p));
            for (usize i {}; i < stride; ++i)
                blends.push(rstd_try(read_patch_blend(bits, reader, channels)));
            if (positions.len() == end) break;
            const auto x =
                rstd::int64_t(p.x) + unpack_residual(rstd_try(reader.read(bits, PatchOffset)));
            const auto y =
                rstd::int64_t(p.y) + unpack_residual(rstd_try(reader.read(bits, PatchOffset)));
            if (x < 0 || y < 0 || x >= width || y >= height) return Err(Error::InvalidData());
            p.x = static_cast<unsigned>(x);
            p.y = static_cast<unsigned>(y);
        }
    }
    rstd_try(reader.finish());
    target.patches      = rstd::move(positions);
    target.patch_blends = rstd::move(blends);
    return Ok(empty {});
}

auto apply_patches(Surface& image, const Frame& frame, FrameTarget& target, Workspace& work)
    -> JxlResult<empty> {
    auto       positions = rstd::move(target.patches);
    auto       blends    = rstd::move(target.patch_blends);
    const auto channels  = frame.metadata.extra.len();
    if (image.extra.len() != channels) return Err(Error::InvalidData());
    auto  scratch = rstd_try(work.make<float>(channels));
    usize offset {};
    for (const auto& patch : positions) {
        const auto&      reference = target.references[usize(patch.source)];
        const Compositor mix { frame.metadata,
                               blends[offset],
                               blends.as_slice().subslice(offset + usize(1), channels),
                               scratch.deref_mut() };
        offset += channels + usize(1);
        // VarDCT positions can extend into the padded block edge.
        if (patch.x >= image.width || patch.y >= image.height) continue;
        const auto rows    = rstd::min(patch.height, image.height - patch.y);
        const auto columns = rstd::min(patch.width, image.width - patch.x);
        for (unsigned y = 0; y < rows; ++y) {
            auto from = usize(patch.sy + y) * usize(reference.width) + usize(patch.sx);
            auto to   = usize(patch.y + y) * usize(image.width) + usize(patch.x);
            for (unsigned x = 0; x < columns; ++x, ++from, ++to) {
                auto old = [&](usize i) {
                    return image.extra[i][to];
                };
                mix.pixel(image.colors[to], old, reference, from, image, to);
            }
        }
    }
    return Ok(empty {});
}

auto blend_frame(Surface            foreground,
                 const Header&      canvas,
                 const Frame&       frame,
                 const FrameTarget& target,
                 Workspace&         work) -> JxlResult<Surface> {
    const auto width    = canvas.coded_width().to_primitive();
    const auto height   = canvas.coded_height().to_primitive();
    const auto channels = frame.metadata.extra.len();
    if (foreground.extra.len() != channels ||
        (! frame.extra_blend.is_empty() && frame.extra_blend.len() != channels))
        return Err(Error::InvalidData());
    const auto full =
        ! frame.x0 && ! frame.y0 && foreground.width == width && foreground.height == height;
    const auto background = [&](Blend blend) -> JxlResult<Blend> {
        auto rule = rstd_try(frame_blend(blend));
        if (usize(rule.source) >= target.references.len() ||
            (rule.mode >= Above && channels != usize() && usize(rule.alpha) >= channels))
            return Err(Error::InvalidData());
        const auto& source = target.references[usize(rule.source)];
        if (source.width &&
            (source.width < width || source.height < height || source.extra.len() != channels))
            return Err(Error::InvalidData());
        return Ok(rule);
    };
    const auto  color = rstd_try(background(frame.blend));
    const auto& base  = target.references[usize(color.source)];
    if (base.width && base.before_color) return Err(Error::InvalidData());
    auto extra = rstd_try(work.reserve<Blend>(channels));
    for (usize i {}; i < channels; ++i)
        extra.push(
            rstd_try(background(frame.extra_blend.is_empty() ? Blend {} : frame.extra_blend[i])));
    auto             scratch = rstd_try(work.make<float>(channels));
    const Compositor mix { frame.metadata, color, extra.as_slice(), scratch.deref_mut() };
    Surface          expanded;
    if (! full) expanded = rstd_try(create_canvas(width, height, channels, work));
    auto& result = full ? foreground : expanded;
    for (unsigned y = 0; y < height; ++y) {
        const auto fy = rstd::int64_t(y) - frame.y0;
        for (unsigned x = 0; x < width; ++x) {
            const auto fx = rstd::int64_t(x) - frame.x0;
            const auto to = usize(y) * usize(width) + usize(x);
            auto       at = [&](const Surface& src) {
                return usize(y) * usize(src.width) + usize(x);
            };
            auto old = [&](usize i) {
                const auto& source = target.references[usize(extra[i].source)];
                return source.width ? source.extra[i][at(source)] : 0.0f;
            };
            const auto bg = base.width ? base.colors[at(base)] : FilterPixel {};
            if (fy < 0 || fy >= foreground.height || fx < 0 || fx >= foreground.width) {
                result.colors[to] = bg;
                for (usize i {}; i < channels; ++i) result.extra[i][to] = old(i);
                continue;
            }
            const auto from = usize(static_cast<unsigned>(fy)) * usize(foreground.width) +
                              usize(static_cast<unsigned>(fx));
            mix.pixel(bg, old, foreground, from, result, to);
        }
    }
    return Ok(rstd::move(result));
}
} // namespace lijxl
