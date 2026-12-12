module;
#include <rstd/macro.hpp>
module lijxl:hf;
import lijxl;
import :common;
import :entropy;
import :dct;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
constexpr array<unsigned, Strategy::count> order_bucket { 0u, 1u, 1u, 1u, 2u,  3u,  4u,  4u,  5u,
                                                          5u, 6u, 6u, 1u, 1u,  1u,  1u,  1u,  1u,
                                                          7u, 8u, 8u, 9u, 10u, 10u, 11u, 12u, 12u };

struct BlockContexts {
    static constexpr unsigned count_buckets   = 37;
    static constexpr unsigned density_buckets = 458;
    static constexpr unsigned orders          = 13;

    struct Thresholds {
        unsigned       count {};
        array<int, 15> values {};

        auto bucket(int value) const noexcept -> unsigned {
            unsigned result = 0;
            for (unsigned i = 0; i < count; ++i) result += value > values[usize(i)];
            return result;
        }
    };

    array<Thresholds, 3> thresholds {};
    Thresholds           quant;
    unsigned             dc_count { 1 };
    unsigned             count { 15 };
    Buffer<unsigned>     map;

    static auto read(Bits& bits, Workspace& work) -> JxlResult<BlockContexts> {
        BlockContexts contexts;
        if (rstd_try(bits.read(1))) return Ok(rstd::move(contexts));
        for (auto& t : contexts.thresholds) {
            t.count = rstd_try(bits.read(4));
            contexts.dc_count *= t.count + 1;
            for (unsigned i = 0; i < t.count; ++i)
                t.values[usize(i)] = unpack_residual(
                    rstd_try(bits.field({ 4, 0 }, { 8, 16 }, { 16, 272 }, { 32, 65808 })));
        }
        auto& quant        = contexts.quant;
        quant.count        = rstd_try(bits.read(4));
        const auto buckets = contexts.dc_count * (quant.count + 1);
        if (buckets > 64) return Err(Error::InvalidData());
        for (unsigned i = 0; i < quant.count; ++i)
            quant.values[usize(i)] =
                1 +
                static_cast<int>(rstd_try(bits.field({ 2, 0 }, { 3, 4 }, { 5, 12 }, { 8, 44 })));
        contexts.map   = rstd_try(work.make<unsigned>(usize(3 * orders * buckets)));
        contexts.count = rstd_try(read_context_map(bits, contexts.map.deref_mut(), work));
        if (contexts.count > 16) return Err(Error::InvalidData());
        return Ok(rstd::move(contexts));
    }

    auto dc(int x, int y, int b) const noexcept -> unsigned {
        if (dc_count == 1) return 0;
        const auto xb = thresholds[usize(0)].bucket(x) * (thresholds[usize(2)].count + 1) +
                        thresholds[usize(2)].bucket(b);
        return xb * (thresholds[usize(1)].count + 1) + thresholds[usize(1)].bucket(y);
    }

    auto lookup(unsigned channel, unsigned order, unsigned dc_index, unsigned qf) const noexcept
        -> unsigned {
        if (map.is_empty()) {
            static constexpr array<unsigned, orders> luma { 0u, 1u, 2u, 2u, 3u, 3u, 4u,
                                                            5u, 6u, 6u, 6u, 6u, 6u };
            static constexpr array<unsigned, orders> chroma { 7u,  8u,  9u,  9u,  10u, 11u, 12u,
                                                              13u, 14u, 14u, 14u, 14u, 14u };
            return (channel == 1 ? luma : chroma)[usize(order)];
        }
        const auto plane = channel < 2 ? 1 - channel : 2;
        const auto group =
            (plane * orders + order) * (quant.count + 1) + quant.bucket(static_cast<int>(qf));
        return map[usize(group * dc_count + dc_index)];
    }

    auto size() const noexcept -> unsigned { return count * (count_buckets + density_buckets); }
};

struct HFPass {
    using Index = rstd::uint16_t;
    array<Buffer<Index>, BlockContexts::orders> orders {};
    unsigned                                    contexts {};
    EntropyCode                                 code;

    static auto read(Bits&                bits,
                     const BlockContexts& contexts,
                     unsigned             used_strategies,
                     unsigned             num_histograms,
                     Workspace&           work) -> JxlResult<HFPass> {
        if (! num_histograms || num_histograms > 65536) return Err(Error::InvalidData());
        HFPass pass;
        rstd_try(pass.read_orders(bits, used_strategies, work));
        pass.contexts = contexts.size();
        pass.code     = rstd_try(EntropyCode::read(bits, num_histograms * pass.contexts, work));
        return Ok(rstd::move(pass));
    }

private:
    static void natural(Strategy strategy, mut_ref<Index[]> order) {
        const auto w     = rstd::cmp::max(strategy.width(), strategy.height());
        const auto h     = rstd::min(strategy.width(), strategy.height());
        const auto ratio = w / h;
        const auto side  = w * 8;
        // LLF stays in raster order. Rectangles skip rows of the square zigzag.
        auto next = w * h;
        for (unsigned d = 0; d <= 2 * (side - 1); ++d) {
            const auto end   = rstd::min(d, side - 1);
            const auto start = d - end;
            for (unsigned i = start; i <= end; ++i) {
                const auto x = d & 1 ? d - i : i;
                if ((d - x) % ratio) continue;
                const auto y       = (d - x) / ratio;
                const auto slot    = x < w && y < h ? y * w + x : next++;
                order[usize(slot)] = static_cast<Index>(y * side + x);
            }
        }
    }

    auto read_orders(Bits& bits, unsigned strategies, Workspace& work) -> JxlResult<empty> {
        const auto custom = rstd_try(bits.field({ 0, 0x5f }, { 0, 0x13 }, { 0, 0 }, { 13, 0 }));
        unsigned   used   = 0;
        array<Strategy, BlockContexts::orders> shapes {};
        for (unsigned i = 0; i < Strategy::count; ++i) {
            const auto order     = order_bucket[usize(i)];
            shapes[usize(order)] = Strategy { i };
            if (strategies & (1u << i)) used |= 1u << order;
        }

        Option<EntropyCode>   permutations;
        Option<EntropyReader> reader;
        if (custom) {
            usize limit {};
            for (unsigned i = 0; i < BlockContexts::orders; ++i) {
                if (custom & (1u << i)) limit += usize(3 * shapes[usize(i)].size());
            }
            permutations.insert(rstd_try(EntropyCode::read(bits, 8, work)));
            reader.insert(rstd_try(EntropyReader::begin(bits, *permutations, work, limit)));
        }
        for (unsigned order = 0; order < BlockContexts::orders; ++order) {
            const auto flag = 1u << order;
            if (! ((used | custom) & flag)) continue;
            const auto    strategy = shapes[usize(order)];
            const auto    size     = strategy.size();
            auto&         target   = orders[usize(order)];
            Buffer<Index> zigzag;
            if (used & flag) {
                zigzag = rstd_try(work.make<Index>(usize(size)));
                natural(strategy, zigzag.deref_mut());
            }
            if (! (custom & flag)) {
                target = rstd::move(zigzag);
                continue;
            }
            if (used & flag) target = rstd_try(work.make<Index>(usize(3 * size)));
            for (unsigned c = 0; c < 3; ++c) {
                rstd_try(read_permutation(
                    bits, *reader, size / 64, size, work, [&](unsigned k, unsigned position) {
                        if (! target.is_empty())
                            target[usize(c * size + k)] = zigzag[usize(position)];
                    }));
            }
        }
        if (reader.is_some()) rstd_try(reader->finish());
        return Ok(empty {});
    }
};

struct BlockPosition {
    unsigned x, y, cx, cy;
    bool     has_chroma;

    BlockPosition(unsigned bx, unsigned by, Chroma chroma)
        : x(bx),
          y(by),
          cx(x >> chroma.hshift),
          cy(y >> chroma.vshift),
          has_chroma((cx << chroma.hshift) == x && (cy << chroma.vshift) == y) {}
};

struct HFReader {
    const HFPass&         pass;
    EntropyReader         symbols;
    Buffer<rstd::uint8_t> nonzeros;
    unsigned              base, width, height;

    static auto begin(Bits&         bits,
                      const HFPass& pass,
                      unsigned      num_histograms,
                      unsigned      blocks_x,
                      unsigned      blocks_y,
                      Workspace&    work) -> JxlResult<HFReader> {
        if (! num_histograms || ! blocks_x || ! blocks_y || blocks_x > 32 || blocks_y > 32)
            return Err(Error::InvalidData());
        const auto index = rstd_try(bits.read(entropy_bit_width(num_histograms - 1)));
        if (index >= num_histograms) return Err(Error::InvalidData());
        const auto blocks = usize(3 * blocks_x * blocks_y);
        return Ok(
            HFReader { pass,
                       rstd_try(EntropyReader::begin(bits, pass.code, work, blocks * usize(64))),
                       rstd_try(work.make<rstd::uint8_t>(blocks)),
                       index * pass.contexts,
                       blocks_x,
                       blocks_y });
    }

    auto block(Bits&                bits,
               const BlockContexts& contexts,
               BlockPosition        position,
               Strategy             strategy,
               unsigned             dc_context,
               unsigned             quant,
               unsigned             chroma_quant,
               unsigned             shift,
               mut_ref<int[]>       coefficients) -> JxlResult<empty> {
        if (usize(strategy.kind) >= order_bucket.len() || dc_context >= contexts.dc_count ||
            shift > 3 || position.x >= width || position.y >= height ||
            strategy.width() > width - position.x || strategy.height() > height - position.y)
            return Err(Error::InvalidData());
        const auto  size      = strategy.size();
        const auto  order     = order_bucket[usize(strategy.kind)];
        const auto& positions = pass.orders[usize(order)];
        if (coefficients.len() < usize(3 * size) ||
            (positions.len() != usize(size) && positions.len() != usize(3 * size)))
            return Err(Error::InvalidData());

        const auto covered = size / 64;
        for (unsigned c : { 1u, 0u, 2u }) {
            if (c != 1 && ! position.has_chroma) continue;
            const auto bx  = c == 1 ? position.x : position.cx;
            const auto by  = c == 1 ? position.y : position.cy;
            const auto ctx = contexts.lookup(c, order, dc_context, c == 1 ? quant : chroma_quant);
            const auto origin    = (c * height + by) * width + bx;
            const auto predicted = predict(origin, bx, by);
            const auto bucket    = predicted < 8 ? predicted : 4 + predicted / 2;
            auto remaining = rstd_try(symbols.read(bits, base + bucket * contexts.count + ctx));
            if (remaining > size - covered) return Err(Error::InvalidData());
            const auto per_block = static_cast<rstd::uint8_t>((remaining + covered - 1) / covered);
            for (unsigned y = 0; y < strategy.height(); ++y)
                for (unsigned x = 0; x < strategy.width(); ++x)
                    nonzeros[usize(origin + y * width + x)] = per_block;

            const auto density  = base + contexts.count * BlockContexts::count_buckets +
                                  ctx * BlockContexts::density_buckets;
            const auto offset   = positions.len() == usize(size) ? 0 : c * size;
            unsigned   previous = remaining <= size / 16;
            for (unsigned k = covered; remaining; ++k) {
                if (remaining > size - k) return Err(Error::InvalidData());
                const auto left = (remaining + covered - 1) / covered;
                const auto model =
                    density + 2 * (count_offset(left) + frequency(k / covered)) + previous;
                const auto symbol = rstd_try(symbols.read(bits, model));
                previous          = symbol != 0;
                if (! symbol) continue;
                --remaining;
                auto&      value = coefficients[usize(c * size + positions[usize(offset + k)])];
                const auto delta = static_cast<unsigned>(unpack_residual(symbol)) << shift;
                value            = static_cast<int>(static_cast<unsigned>(value) + delta);
            }
        }
        return Ok(empty {});
    }

    auto finish() const -> JxlResult<empty> { return symbols.finish(); }

private:
    auto predict(unsigned origin, unsigned x, unsigned y) const noexcept -> unsigned {
        if (! x && ! y) return 32;
        if (! x) return nonzeros[usize(origin - width)];
        if (! y) return nonzeros[usize(origin - 1)];
        return (nonzeros[usize(origin - 1)] + nonzeros[usize(origin - width)] + 1u) / 2;
    }

    static auto frequency(unsigned k) noexcept -> unsigned {
        if (k < 16) return k - 1;
        if (k < 32) return 15 + (k - 16) / 2;
        return 23 + (k - 32) / 4;
    }

    static auto count_offset(unsigned count) noexcept -> unsigned {
        if (count <= 2) return (count - 1) * 31;
        if (count <= 4) return 62;
        if (count <= 8) return 93;
        if (count <= 12) return 123;
        if (count <= 20) return 152;
        if (count <= 32) return 180;
        return 206;
    }
};
} // namespace lijxl
