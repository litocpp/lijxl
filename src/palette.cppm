module;
#include <rstd/macro.hpp>
module lijxl:palette;
import lijxl;
import :common;
import :predict;
import :planes;

using namespace rstd::prelude;

namespace lijxl
{
struct Palette {
    unsigned first {}, deltas {}, predictor {};

    static auto read(Bits& bits, unsigned first, Planes& planes, Workspace& work)
        -> JxlResult<Palette> {
        const auto count = rstd_try(bits.field({ 0, 1 }, { 0, 3 }, { 0, 4 }, { 13, 1 }));
        if (! planes.equal(first, count)) return Err(Error::InvalidData());
        const auto colors = rstd_try(bits.field({ 8, 0 }, { 10, 256 }, { 12, 1280 }, { 16, 5376 }));
        const auto deltas = rstd_try(bits.field({ 0, 0 }, { 8, 1 }, { 10, 257 }, { 16, 1281 }));
        const auto predictor = rstd_try(bits.read(4));
        if (predictor > 13) return Err(Error::InvalidData());

        // The first selected channel becomes the index plane, even for a palette of palettes.
        if (count > 1) planes.erase(first + 1, count - 1);
        rstd_try(planes.insert(0, 1, work));
        planes.channels[usize()] = Plane { colors + deltas, count, {}, -1, -1 };
        if (first < planes.meta) planes.meta -= count - 1;
        ++planes.meta;
        return Ok(Palette { first, deltas, predictor });
    }

    auto
    undo(Planes& planes, const PredictorConfig& config, unsigned bit_depth, Workspace& work) const
        -> JxlResult<empty> {
        if (! planes.meta || planes.channels.is_empty()) return Err(Error::InvalidData());
        const auto table = rstd::move(planes.channels[usize()]);
        planes.erase(0, 1);
        --planes.meta;
        rstd_try(expand(planes, table, config, bit_depth, work));
        if (first < planes.meta) planes.meta += table.height - 1;
        return Ok(empty {});
    }

    auto undo_tile(Planes& tile, const Plane& table, unsigned bit_depth, Workspace& work) const
        -> JxlResult<empty> {
        if (predictor || tile.meta) return Err(Error::InvalidData());
        return expand(tile, table, PredictorConfig {}, bit_depth, work);
    }

private:
    auto expand(Planes&                planes,
                const Plane&           table,
                const PredictorConfig& config,
                unsigned               bit_depth,
                Workspace&             work) const -> JxlResult<empty> {
        const auto count = table.height;
        if (! count || usize(first) >= planes.channels.len()) return Err(Error::InvalidData());
        if (count > 1) rstd_try(planes.insert(first + 1, count - 1, work));
        const auto& indices = planes.channels[usize(first)];
        // Restore the first channel in place after the others have consumed all indices.
        for (auto c = count; c > 0;) {
            --c;
            auto& plane = planes.channels[usize(first + c)];
            if (c) {
                plane.width   = indices.width;
                plane.height  = indices.height;
                plane.hshift  = indices.hshift;
                plane.vshift  = indices.vshift;
                plane.samples = rstd_try(work.make<int>(indices.samples.len()));
            }
            const auto source = c ? indices.samples.as_slice() : slice<int> {};
            rstd_try(restore(table, source, c, plane, config, bit_depth, work));
        }
        return Ok(empty {});
    }

    static auto implicit_delta(int index, unsigned component, unsigned depth) noexcept -> int {
        using Delta = array<int, 3>;
        static constexpr array<Delta, 72> offsets {
            Delta { 0, 0, 0 },       Delta { 4, 4, 4 },       Delta { 11, 0, 0 },
            Delta { 0, 0, -13 },     Delta { 0, -12, 0 },     Delta { -10, -10, -10 },
            Delta { -18, -18, -18 }, Delta { -27, -27, -27 }, Delta { -18, -18, 0 },
            Delta { 0, 0, -32 },     Delta { -32, 0, 0 },     Delta { -37, -37, -37 },
            Delta { 0, -32, -32 },   Delta { 24, 24, 45 },    Delta { 50, 50, 50 },
            Delta { -45, -24, -24 }, Delta { -24, -45, -45 }, Delta { 0, -24, -24 },
            Delta { -34, -34, 0 },   Delta { -24, 0, -24 },   Delta { -45, -45, -24 },
            Delta { 64, 64, 64 },    Delta { -32, 0, -32 },   Delta { 0, -32, 0 },
            Delta { -32, 0, 32 },    Delta { -24, -45, -24 }, Delta { 45, 24, 45 },
            Delta { 24, -24, -45 },  Delta { -45, -24, 24 },  Delta { 80, 80, 80 },
            Delta { 64, 0, 0 },      Delta { 0, 0, -64 },     Delta { 0, -64, -64 },
            Delta { -24, -24, 45 },  Delta { 96, 96, 96 },    Delta { 64, 64, 0 },
            Delta { 45, -24, -24 },  Delta { 34, -34, 0 },    Delta { 112, 112, 112 },
            Delta { 24, -45, -45 },  Delta { 45, 45, -24 },   Delta { 0, -32, 32 },
            Delta { 24, -24, 45 },   Delta { 0, 96, 96 },     Delta { 45, -24, 24 },
            Delta { 24, -45, -24 },  Delta { -24, -45, 24 },  Delta { 0, -64, 0 },
            Delta { 96, 0, 0 },      Delta { 128, 128, 128 }, Delta { 64, 0, 64 },
            Delta { 144, 144, 144 }, Delta { 96, 96, 0 },     Delta { -36, -36, 36 },
            Delta { 45, -24, -45 },  Delta { 45, -45, -24 },  Delta { 0, 0, -96 },
            Delta { 0, 128, 128 },   Delta { 0, 96, 0 },      Delta { 45, 24, -45 },
            Delta { -128, 0, 0 },    Delta { 24, -45, 24 },   Delta { -45, 24, -45 },
            Delta { 64, 0, -64 },    Delta { 64, -64, -64 },  Delta { 96, 0, 96 },
            Delta { 45, -45, 24 },   Delta { 24, 45, -45 },   Delta { 64, 64, -64 },
            Delta { 128, 128, 0 },   Delta { 0, 0, -128 },    Delta { -24, 45, -45 },
        };
        const auto slot  = -(index + 1) % 143;
        const auto scale = 1 << (depth > 8 ? depth - 8 : 0);
        const auto value = offsets[usize((slot + 1) / 2)][usize(component)] * scale;
        return slot & 1 ? value : -value;
    }

    static auto entry(const Plane& table, int index, unsigned component, unsigned depth) -> int {
        if (index >= 0 && static_cast<unsigned>(index) < table.width)
            return table.samples[usize(component) * usize(table.width) + usize(index)];
        if (component >= 3) return 0;
        // Only implicit entries use a precision capped at 24 bits.
        depth = rstd::cmp::min(depth, 24u);
        if (index < 0) return implicit_delta(index, component, depth);

        const auto position = static_cast<unsigned>(index) - table.width;
        const auto peak     = (1u << depth) - 1;
        if (position < 64) {
            const auto level = (position >> (2 * component)) & 3;
            return static_cast<int>((level * peak >> 2) + (1u << (depth > 3 ? depth - 3 : 0)));
        }
        const auto divisor = component == 0 ? 1u : component == 1 ? 5u : 25u;
        const auto level   = (position - 64) / divisor % 5;
        return static_cast<int>(level * peak >> 2);
    }

    auto restore(const Plane&           table,
                 slice<int>             indices,
                 unsigned               component,
                 Plane&                 plane,
                 const PredictorConfig& config,
                 unsigned               depth,
                 Workspace&             work) const -> JxlResult<empty> {
        if (plane.samples.is_empty()) return Ok(empty {});
        const bool        compact = table.height == 1 && ! deltas && ! predictor;
        WeightedPredictor weighted;
        if (predictor == 6) rstd_try(weighted.init(plane.width, work));
        usize offset {};
        for (unsigned y = 0; y < plane.height; ++y) {
            for (unsigned x = 0; x < plane.width; ++x, ++offset) {
                auto index = component ? indices[offset] : plane.samples[offset];
                if (compact)
                    index =
                        index < 0 ? 0 : rstd::cmp::min(index, static_cast<int>(table.width) - 1);
                Wide       sample   = entry(table, index, component, depth);
                const bool relative = index < static_cast<int>(deltas);
                if (predictor == 6) {
                    // Absolute entries also contribute to the next weighted estimate.
                    const auto neighbors = Neighbors::at(plane, x, y);
                    const auto guess     = weighted.predict(config, neighbors, plane.width, x, y);
                    if (relative) sample += guess;
                    weighted.update(static_cast<int>(sample));
                } else if (relative && predictor) {
                    sample += Neighbors::at(plane, x, y).predict(predictor, 0);
                }
                plane.samples[offset] = static_cast<int>(sample);
            }
        }
        return Ok(empty {});
    }
};
} // namespace lijxl
