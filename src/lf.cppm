module;
#include <rstd/macro.hpp>
module lijxl:lf;
import lijxl;
import :common;
import :dct;
import :planes;
import :predict;
import :streams;
import :hf;
import :quant;

using namespace rstd::prelude;

namespace lijxl
{
struct Correlation {
    float x {}, b { 1.0f }, scale { 1.0f / 84 };
    float dc_x {}, dc_b { 1.0f };

    static auto read(Bits& bits) -> JxlResult<Correlation> {
        Correlation model;
        if (! rstd_try(bits.read(1))) {
            const auto factor = rstd_try(bits.field({ 0, 84 }, { 0, 256 }, { 8, 2 }, { 16, 258 }));
            model.scale       = 1.0f / static_cast<float>(factor);
            model.x           = rstd_try(bits.read_f16());
            model.b           = rstd_try(bits.read_f16());
            if (f32(model.x).abs() > f32(4) || f32(model.b).abs() > f32(4))
                return Err(Error::InvalidData());
            model.dc_x = model.x + (static_cast<int>(rstd_try(bits.read(8))) - 128) * model.scale;
            model.dc_b = model.b + (static_cast<int>(rstd_try(bits.read(8))) - 128) * model.scale;
        }
        return Ok(model);
    }

    auto ratio(float base, int value) const -> float {
        return base + static_cast<float>(rstd::cmp::max(-128, rstd::cmp::min(127, value))) * scale;
    }
};

struct DctBlock {
    Strategy strategy { Strategy::count };
    unsigned dc_context {}, quant {};
    float    correlation_x {}, correlation_b {};
};

struct BlockRect {
    unsigned left, top, width, height;

    auto plane(unsigned shift = 0) const -> Plane {
        const auto round = (1u << shift) - 1;
        return Plane { (width + round) >> shift,
                       (height + round) >> shift,
                       {},
                       static_cast<int>(shift),
                       static_cast<int>(shift) };
    }
};

struct LowFrequency {
    unsigned                width, height;
    Buffer<DctBlock>        blocks;
    array<Buffer<float>, 3> dc;
    Buffer<float>           slopes;
    unsigned                strategies {}, max_size {};

    static auto make(const Header& header, const LoopFilter& filter, Workspace& work)
        -> JxlResult<LowFrequency> {
        LowFrequency grid {};
        grid.width       = (header.coded_width().to_primitive() + 7) / 8;
        grid.height      = (header.coded_height().to_primitive() + 7) / 8;
        const auto count = usize(grid.width) * usize(grid.height);
        grid.blocks      = rstd_try(work.make<DctBlock>(count));
        for (auto& c : grid.dc) c = rstd_try(work.make<float>(count));
        if (filter.epf_iters) grid.slopes = rstd_try(work.make<float>(count));
        return Ok(rstd::move(grid));
    }

    auto index(unsigned x, unsigned y) const -> usize { return usize(y) * usize(width) + usize(x); }

    auto group(unsigned i, unsigned size) const -> BlockRect {
        const auto columns = (width + size - 1) / size;
        const auto x = i % columns * size, y = i / columns * size;
        return BlockRect { x, y, rstd::min(size, width - x), rstd::min(size, height - y) };
    }

    auto read_dc(Bits&                         bits,
                 const Option<PredictionTree>& tree,
                 unsigned                      id,
                 BlockRect                     rect,
                 unsigned                      depth,
                 const BlockContexts&          contexts,
                 const Quantization&           quant,
                 const Correlation&            model,
                 Workspace&                    work) -> JxlResult<empty> {
        const float precision = 1.0f / static_cast<float>(1u << rstd_try(bits.read(2)));
        auto        values    = rstd_try(Planes::make(3, work));
        for (auto& plane : values.channels) plane = rect.plane();
        rstd_try(read_modular_stream(bits, tree, id, values, depth, work));
        const auto& planes = values.channels;
        const auto  fx = quant.dc[usize()] * precision, fy = quant.dc[usize(1)] * precision,
                    fb = quant.dc[usize(2)] * precision;
        usize       i {};
        for (unsigned y = 0; y < rect.height; ++y) {
            for (unsigned x = 0; x < rect.width; ++x, ++i) {
                const auto  dst = index(x + rect.left, y + rect.top);
                const auto  sx = planes[usize(1)].samples[i], sy = planes[usize()].samples[i],
                            sb         = planes[usize(2)].samples[i];
                const float luma       = static_cast<float>(sy) * fy;
                dc[usize()][dst]       = madd(model.dc_x, luma, static_cast<float>(sx) * fx);
                dc[usize(1)][dst]      = luma;
                dc[usize(2)][dst]      = madd(model.dc_b, luma, static_cast<float>(sb) * fb);
                blocks[dst].dc_context = contexts.dc(sx, sy, sb);
            }
        }
        return Ok(empty {});
    }

    auto read_layout(Bits&                         bits,
                     const Option<PredictionTree>& tree,
                     unsigned                      id,
                     BlockRect                     rect,
                     unsigned                      depth,
                     const LoopFilter&             filter,
                     const Quantization&           quant,
                     const Correlation&            model,
                     Workspace&                    work) -> JxlResult<empty> {
        const auto area = rect.width * rect.height;
        const auto count =
            1 + rstd_try(bits.read(32u - u32(area - 1).leading_zeros().to_primitive()));
        if (count > area) return Err(Error::InvalidData());
        auto  values     = rstd_try(Planes::make(4, work));
        auto& planes     = values.channels;
        planes[usize()]  = rect.plane(3);
        planes[usize(1)] = rect.plane(3);
        planes[usize(2)] = Plane { count, 2, {} };
        planes[usize(3)] = rect.plane();
        rstd_try(read_modular_stream(bits, tree, id, values, depth, work));
        const auto& pairs     = planes[usize(2)].samples;
        const auto& sharpness = planes[usize(3)].samples;
        unsigned    next      = 0;
        for (unsigned y = 0; y < rect.height; ++y) {
            for (unsigned x = 0; x < rect.width; ++x) {
                const auto bx = rect.left + x, by = rect.top + y;
                const auto position = index(bx, by);
                auto&      block    = blocks[position];
                if (block.strategy.kind != Strategy::count) continue;
                if (next >= count) return Err(Error::InvalidData());
                const Strategy strategy { static_cast<unsigned>(pairs[usize(next)]) };
                if (strategy.kind >= Strategy::count) return Err(Error::InvalidData());
                const auto w = strategy.width(), h = strategy.height();
                if (x + w > rect.width || y + h > rect.height || (bx % 32) + w > 32 ||
                    (by % 32) + h > 32)
                    return Err(Error::InvalidData());
                strategies |= 1u << strategy.kind;
                max_size    = rstd::cmp::max(max_size, strategy.size());
                block.quant = 1u + static_cast<unsigned>(rstd::cmp::min(
                                       255, rstd::cmp::max(0, pairs[usize(count + next)])));
                ++next;
                const auto tile     = usize(y / 8 * planes[usize()].width + x / 8);
                block.correlation_x = model.ratio(model.x, planes[usize()].samples[tile]);
                block.correlation_b = model.ratio(model.b, planes[usize(1)].samples[tile]);
                const auto sigma =
                    filter.quant_multiplier /
                    (quant.scale * static_cast<float>(block.quant) * -1.1715728752538099f);
                for (unsigned dy = 0; dy < h; ++dy) {
                    for (unsigned dx = 0; dx < w; ++dx) {
                        const auto dest = index(bx + dx, by + dy);
                        if (blocks[dest].strategy.kind != Strategy::count)
                            return Err(Error::InvalidData());
                        blocks[dest].strategy = strategy;
                        const auto sharp =
                            static_cast<unsigned>(sharpness[usize((y + dy) * rect.width + x + dx)]);
                        if (sharp >= 8) return Err(Error::InvalidData());
                        if (filter.epf_iters)
                            slopes[dest] =
                                1.0f /
                                rstd::cmp::min(-1e-4f, sigma * filter.sharpness[usize(sharp)]);
                    }
                }
            }
        }
        if (next != count) return Err(Error::InvalidData());
        return Ok(empty {});
    }

    auto smooth(const array<float, 3>& weights, Workspace& work) -> JxlResult<empty> {
        if (width < 3 || height < 3) return Ok(empty {});
        constexpr float side = 0.20345139757231578f, corner = 0.0334829185968739f;
        constexpr float center  = 1.0f - 4.0f * (side + corner);
        const auto      stride  = usize(width);
        auto            pending = rstd_try((work.make<array<float, 3>>(stride * usize(2))));
        auto            commit  = [&](unsigned y) {
            for (unsigned x = 1; x + 1 < width; ++x) {
                const auto& pixel = pending[usize(y % 2 * width + x)];
                for (usize c {}; c < usize(3); ++c) dc[c][index(x, y)] = pixel[c];
            }
        };
        for (unsigned y = 1; y + 1 < height; ++y) {
            for (unsigned x = 1; x + 1 < width; ++x) {
                const auto pos = index(x, y), lo = pos - stride, hi = pos + stride;
                auto&      pixel = pending[usize(y % 2 * width + x)];
                float      gap   = 0.5f;
                for (usize c {}; c < usize(3); ++c) {
                    const auto& p       = dc[c];
                    const float sides   = (p[pos - usize(1)] + p[pos + usize(1)]) + (p[lo] + p[hi]);
                    const float corners = (p[lo - usize(1)] + p[lo + usize(1)]) +
                                          (p[hi - usize(1)] + p[hi + usize(1)]);
                    const auto  base    = madd(sides, side, p[pos] * center);
                    pixel[c]            = madd(corners, corner, base) - p[pos];
                    gap = rstd::cmp::max(gap, f32(pixel[c] / weights[c]).abs().to_primitive());
                }
                const auto blend = rstd::cmp::max(0.0f, 3.0f - 4.0f * gap);
                for (usize c {}; c < usize(3); ++c) pixel[c] = madd(pixel[c], blend, dc[c][pos]);
            }
            if (y > 1) commit(y - 1);
        }
        commit(height - 2);
        return Ok(empty {});
    }
};
} // namespace lijxl
