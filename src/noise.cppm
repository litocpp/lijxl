module;
#include <rstd/macro.hpp>
module lijxl:noise;
import lijxl;
import :common;
import :filter;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
using Word = rstd::uint64_t;

auto mix_seed(Word value) noexcept -> Word {
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
    return value ^ (value >> 31);
}

struct NoiseStream {
    array<Word, 8> a {}, b {};

    void reset(Word frame, Word origin) {
        frame += 0x9e3779b97f4a7c15ull;
        origin += 0x9e3779b97f4a7c15ull;
        for (usize i {}; i < a.len(); ++i) {
            a[i] = frame = mix_seed(frame);
            b[i] = origin = mix_seed(origin);
        }
    }

    auto next(usize lane) -> Word {
        auto       x   = a[lane];
        const auto y   = b[lane];
        const auto sum = x + y;
        a[lane]        = y;
        x ^= x << 23;
        b[lane] = x ^ (x >> 18) ^ y ^ (y >> 5);
        return sum;
    }

    void skip(unsigned batches) {
        for (unsigned k = 0; k < batches; ++k)
            for (usize i {}; i < a.len(); ++i) next(i);
    }

    void fill(mut_ref<FilterPixel[]> row, usize channel) {
        const auto sample = [](unsigned bits) {
            return f32::from_bits(u32(0x3f800000u | (bits >> 9))).to_primitive();
        };
        // Each row consumes whole batches of 16 samples, including the discarded tail.
        for (usize x {}; x < row.len(); x += usize(16)) {
            for (usize i {}; i < a.len(); ++i) {
                const auto bits = next(i);
                const auto pos  = x + i * usize(2);
                if (pos < row.len()) row[pos][channel] = sample(static_cast<unsigned>(bits));
                if (pos + usize(1) < row.len())
                    row[pos + usize(1)][channel] = sample(static_cast<unsigned>(bits >> 32));
            }
        }
    }
};

struct NoiseGroup {
    array<NoiseStream, 3> streams {};

    void reset(const FrameTarget& target, unsigned x, unsigned y, unsigned width, unsigned height) {
        streams[usize()].reset((Word(target.visible_index) << 32) | target.hidden_index,
                               (Word(x) << 32) | y);
        // The three planes are consecutive in the group stream but rendered row by row.
        const auto batches = ((width + 15) / 16) * height;
        for (usize c(1); c < streams.len(); ++c) {
            streams[c] = streams[c - usize(1)];
            streams[c].skip(batches);
        }
    }
};

using Rows = array<slice<FilterPixel>, 5>;

auto convolve(const Rows& rows, usize x) -> FilterPixel {
    FilterPixel result;
    for (usize c {}; c < usize(3); ++c) {
        float neighbors = 0;
        for (usize dx {}; dx < usize(5); ++dx) {
            neighbors += rows[usize()][x + dx][c];
            neighbors += rows[usize(1)][x + dx][c];
            neighbors += rows[usize(3)][x + dx][c];
            neighbors += rows[usize(4)][x + dx][c];
        }
        const auto center = rows[usize(2)];
        neighbors += center[x][c];
        neighbors += center[x + usize(1)][c];
        neighbors += center[x + usize(3)][c];
        neighbors += center[x + usize(4)][c];
        result[c] = 0.22f * madd(neighbors, 0.16f, -3.84f * center[x + usize(2)][c]);
    }
    return result;
}

auto strength(const NoiseParams& params, float value) -> float {
    const auto index = value * 3.0f;
    if (! (index > 0)) return params.lut[usize()];
    if (index >= 7) return params.lut[usize(7)];
    const auto i  = static_cast<unsigned>(index);
    const auto lo = params.lut[usize(i)];
    return madd(params.lut[usize(i + 1)] - lo, index - static_cast<float>(i), lo);
}

void add_noise(FilterPixel& color, const FilterPixel& noise, const FrameTarget& target) {
    auto&      x      = color[usize()];
    auto&      y      = color[usize(1)];
    auto&      b      = color[usize(2)];
    const auto common = noise[usize(2)] * (127.0f / 128);
    const auto r      = strength(target.noise, y + x) * madd(noise[usize()], 1.0f / 128, common);
    const auto g      = strength(target.noise, y - x) * madd(noise[usize(1)], 1.0f / 128, common);
    const auto sum    = r + g;
    x += madd(target.base_x, sum, r - g);
    y += sum;
    b = madd(target.base_b, sum, b);
}
} // namespace

auto read_noise(Bits& bits) -> JxlResult<NoiseParams> {
    NoiseParams params;
    for (auto& value : params.lut)
        value = static_cast<float>(rstd_try(bits.read(10))) * (1.0f / 1024);
    return Ok(params);
}

auto apply_noise(Surface& image, const Frame& frame, const FrameTarget& target, Workspace& work)
    -> JxlResult<empty> {
    bool active = false;
    for (float value : target.noise.lut) active |= value > 0.001f;
    if (! active) return Ok(empty {});

    const auto width = image.width, height = image.height, dim = frame.grid.group_dim;
    const auto stride   = usize(width) + usize(4);
    auto       groups   = rstd_try(work.make<NoiseGroup>(usize((width - 1) / dim + 1)));
    auto       ring     = rstd_try(work.make<FilterPixel>(stride * usize(rstd::min(5u, height))));
    const auto generate = [&](unsigned y) {
        auto row = ring.deref_mut().subslice(usize(y % 5) * stride, stride);
        for (unsigned x = 0; x < width; x += dim) {
            auto&      group = groups[usize(x / dim)];
            const auto w     = rstd::min(width - x, dim);
            if (y % dim == 0) group.reset(target, x, y, w, rstd::min(height - y, dim));
            for (usize c {}; c < usize(3); ++c)
                group.streams[c].fill(row.subslice(usize(x + 2), usize(w)), c);
        }
        // Mirror the frame edges only. Adjacent groups share the same convolution window.
        for (int i = 0; i < 2; ++i) {
            const auto w          = static_cast<int>(width);
            row[usize(i)]         = row[usize(2) + FilterWindow::mirror(i - 2, w)];
            row[usize(w + i + 2)] = row[usize(2) + FilterWindow::mirror(w + i, w)];
        }
    };
    unsigned next = 0;
    for (unsigned y = 0; y < height; ++y) {
        while (next < height && next <= y + 2) generate(next++);
        Rows rows {};
        for (int i = 0; i < 5; ++i) {
            const auto src =
                FilterWindow::mirror(static_cast<int>(y) + i - 2, static_cast<int>(height));
            rows[usize(i)] = ring.as_slice().subslice((src % usize(5)) * stride, stride);
        }
        auto pos = usize(y) * usize(width);
        for (usize x {}; x < usize(width); ++x)
            add_noise(image.colors[pos++], convolve(rows, x), target);
    }
    return Ok(empty {});
}
} // namespace lijxl
