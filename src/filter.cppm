module;
#include <rstd/macro.hpp>
module lijxl:filter;
import lijxl;
import :common;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
using FilterPixel = array<float, 3>;

auto filter_madd(float a, float b, float c) noexcept -> float {
    return rstd::num::mul_add(f32(a), f32(b), f32(c)).to_primitive();
}

struct FilterWindow {
    array<slice<FilterPixel>, 7> rows {};
    array<usize, 7>              columns {};

    static auto mirror(int i, int length) noexcept -> usize {
        while (i < 0 || i >= length) {
            i = i < 0 ? -1 - i : length - 1 - (i - length);
        }
        return usize(i);
    }

    auto at(int dy, int dx) const noexcept -> const FilterPixel& {
        return rows[usize(3 + dy)][columns[usize(3 + dx)]];
    }
};

struct FilterImage {
    int                 width, height;
    Buffer<FilterPixel> pixels, pending;

    template<int radius>
    void apply(auto compute) {
        FilterWindow window;
        const auto   stride = usize(width);
        const auto   slot   = [&](int y) {
            return usize(y % (radius + 1)) * stride;
        };
        const auto commit = [&](int y) {
            rstd::slice_::copy_from_slice(pixels.deref_mut().subslice(usize(y) * stride, stride),
                                          pending.as_slice().subslice(slot(y), stride));
        };
        int next = 0;
        for (int y = 0; y < height; ++y) {
            for (int dy = -radius; dy <= radius; ++dy) {
                const auto row             = FilterWindow::mirror(y + dy, height);
                window.rows[usize(3 + dy)] = pixels.as_slice().subslice(row * stride, stride);
            }
            auto out = slot(y);
            for (int x = 0; x < width; ++x) {
                for (int dx = -radius; dx <= radius; ++dx)
                    window.columns[usize(3 + dx)] = FilterWindow::mirror(x + dx, width);
                pending[out++] = compute(window, x, y);
            }
            // A row may only be replaced after the last window that reads it.
            if (y >= radius) commit(next++);
        }
        while (next < height) commit(next++);
    }

    void gaborish(const LoopFilter& filter) {
        FilterPixel center, axial, diagonal;
        for (usize c {}; c < usize(3); ++c) {
            const auto a = filter.gab_weights[c * usize(2)];
            const auto b = filter.gab_weights[c * usize(2) + usize(1)];
            center[c]    = 1.0f / (1.0f + 4.0f * (a + b));
            axial[c]     = a * center[c];
            diagonal[c]  = b * center[c];
        }
        apply<1>([&](const FilterWindow& p, int, int) {
            FilterPixel result;
            for (usize c {}; c < usize(3); ++c) {
                const auto sides =
                    (p.at(0, -1)[c] + p.at(0, 1)[c]) + (p.at(-1, 0)[c] + p.at(1, 0)[c]);
                const auto corners =
                    (p.at(-1, -1)[c] + p.at(-1, 1)[c]) + (p.at(1, -1)[c] + p.at(1, 1)[c]);
                const auto cross = filter_madd(sides, axial[c], p.at(0, 0)[c] * center[c]);
                result[c]        = filter_madd(corners, diagonal[c], cross);
            }
            return result;
        });
    }

    template<unsigned pass>
    void edge_preserving(const LoopFilter& filter, float inverse_sigma, float multiplier) {
        struct Offset {
            int y, x;
        };
        constexpr array<Offset, 12> diamond {
            Offset { -2, 0 }, Offset { -1, -1 }, Offset { -1, 0 }, Offset { -1, 1 },
            Offset { 0, -2 }, Offset { 0, -1 },  Offset { 0, 1 },  Offset { 0, 2 },
            Offset { 1, -1 }, Offset { 1, 0 },   Offset { 1, 1 },  Offset { 2, 0 }
        };
        constexpr array<Offset, 4> adjacent {
            Offset { -1, 0 }, Offset { 0, -1 }, Offset { 0, 1 }, Offset { 1, 0 }
        };
        constexpr array<Offset, 5> patch  = pass == 0 ? array<Offset, 5> { Offset { 0, 0 },
                                                                           Offset { -1, 0 },
                                                                           Offset { 0, -1 },
                                                                           Offset { 1, 0 },
                                                                           Offset { 0, 1 } }
                                                      : array<Offset, 5> { Offset { -1, 0 },
                                                                           Offset { 0, -1 },
                                                                           Offset { 0, 0 },
                                                                           Offset { 0, 1 },
                                                                           Offset { 1, 0 } };
        const float                border = multiplier * filter.border_mul;
        apply<3 - pass>([&](const FilterWindow& p, int x, int y) {
            const bool  boundary = (x & 7) == 0 || (x & 7) == 7 || (y & 7) == 0 || (y & 7) == 7;
            const auto  scale    = inverse_sigma * (boundary ? border : multiplier);
            const auto& center   = p.at(0, 0);
            FilterPixel sum      = center;
            float       total    = 1.0f;
            const auto  add      = [&](Offset offset) {
                const auto& neighbor = p.at(offset.y, offset.x);
                float       distance = 0;
                for (usize c {}; c < usize(3); ++c) {
                    float sad = 0;
                    if constexpr (pass == 2) {
                        sad = f32(center[c] - neighbor[c]).abs().to_primitive();
                    } else {
                        for (auto d : patch) {
                            const auto a = p.at(d.y, d.x)[c];
                            const auto b = p.at(d.y + offset.y, d.x + offset.x)[c];
                            sad += f32(a - b).abs().to_primitive();
                        }
                    }
                    distance = filter_madd(sad, filter.channel_scale[c], distance);
                }
                const float weight = filter_madd(distance, scale, 1.0f);
                if (weight <= 0) return;
                total += weight;
                for (usize c {}; c < usize(3); ++c)
                    sum[c] = filter_madd(weight, neighbor[c], sum[c]);
            };
            if constexpr (pass == 0) {
                for (auto offset : diamond) add(offset);
            } else {
                for (auto offset : adjacent) add(offset);
            }
            const float normalization = 1.0f / total;
            for (auto& value : sum) value *= normalization;
            return sum;
        });
    }
};

auto filter_colors(slice<Plane>      planes,
                   const Header&     header,
                   const LoopFilter& filter,
                   Workspace&        work) -> JxlResult<Buffer<FilterPixel>> {
    const auto width  = header.coded_width().to_primitive();
    const auto height = header.coded_height().to_primitive();
    const auto count  = usize(width) * usize(height);
    const auto colors = header.grayscale ? usize(1) : usize(3);
    if (! width || ! height || planes.len() < colors) return Err(Error::InvalidData());
    for (usize c {}; c < colors; ++c) {
        if (planes[c].width != width || planes[c].height != height ||
            planes[c].samples.len() != count)
            return Err(Error::InvalidData());
    }
    const auto  radius = filter.epf_iters == 3 ? 3u : filter.epf_iters ? 2u : 1u;
    FilterImage image { static_cast<int>(width),
                        static_cast<int>(height),
                        rstd_try(work.make<FilterPixel>(count)),
                        rstd_try(work.make<FilterPixel>(usize(width) *
                                                        usize(rstd::min(height, radius + 1)))) };
    const float scale =
        1.0f / static_cast<float>((1u << header.bits_per_sample.to_primitive()) - 1);
    for (usize i {}; i < count; ++i) {
        for (usize c {}; c < usize(3); ++c)
            image.pixels[i][c] =
                static_cast<float>(planes[header.grayscale ? usize() : c].samples[i]) * scale;
    }
    if (filter.gab) image.gaborish(filter);
    if (filter.epf_iters) {
        // The EPF slope is 4 * (sqrt(0.5) - 1) / sigma. Skip smoothing below sigma 0.3.
        const float inverse_sigma = -1.1715728752538099f / filter.sigma;
        if (inverse_sigma >= -3.9052429175126997f) {
            if (filter.epf_iters == 3)
                image.edge_preserving<0>(
                    filter, inverse_sigma, static_cast<float>(filter.pass0_scale * 1.65));
            image.edge_preserving<1>(filter, inverse_sigma, 1.65f);
            if (filter.epf_iters >= 2)
                image.edge_preserving<2>(
                    filter, inverse_sigma, static_cast<float>(filter.pass2_scale * 1.65));
        }
    }
    return Ok(rstd::move(image.pixels));
}
} // namespace lijxl
