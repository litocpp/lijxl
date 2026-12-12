module;
#include <rstd/macro.hpp>
module lijxl:predict;
import lijxl;
import :common;
import :entropy;

using namespace rstd::prelude;

namespace lijxl
{
using Wide = rstd::int64_t;

struct Plane {
    unsigned    width {}, height {};
    Buffer<int> samples;
    int         hshift {}, vshift {};

    auto same_layout(const Plane& other) const noexcept -> bool {
        return width == other.width && height == other.height && hshift == other.hshift &&
               vshift == other.vshift;
    }
};

struct PredictorConfig {
    array<unsigned, 7> coefficients { 16u, 10u, 7u, 7u, 7u, 0u, 0u };
    array<unsigned, 4> weights { 13u, 12u, 12u, 12u };

    static auto read(Bits& bits) -> JxlResult<PredictorConfig> {
        PredictorConfig config;
        if (! rstd_try(bits.read(1))) {
            for (usize i {}; i < config.coefficients.len(); ++i)
                config.coefficients[i] = rstd_try(bits.read(5));
            for (usize i {}; i < config.weights.len(); ++i)
                config.weights[i] = rstd_try(bits.read(4));
        }
        return Ok(config);
    }
};

auto unpack_residual(unsigned value) noexcept -> int {
    return static_cast<int>((value >> 1) ^ (0u - (value & 1u)));
}

struct Decision {
    unsigned property {};
    int      value {};
    unsigned child_or_context {};
    unsigned predictor {};
    unsigned multiplier {};
};

struct PredictionTree {
    Buffer<Decision> decisions;
    EntropyCode      code;
    bool             weighted {};

    static auto read(Bits& bits, usize limit, Workspace& work) -> JxlResult<PredictionTree> {
        auto     nodes    = rstd_try(work.reserve<Decision>(rstd::cmp::min(limit, usize(16))));
        unsigned leaves   = 0;
        bool     weighted = false;
        {
            auto tree_code = rstd_try(EntropyCode::read(bits, 6, work));
            auto reader = rstd_try(EntropyReader::begin(bits, tree_code, work, limit * usize(5)));
            unsigned required = 1;
            while (nodes.len() < usize(required)) {
                Decision   node;
                const auto property = rstd_try(reader.read(bits, 1));
                if (property > 256) return Err(Error::InvalidData());
                node.property = property;
                if (property == 0) {
                    node.child_or_context = leaves++;
                    node.predictor        = rstd_try(reader.read(bits, 2));
                    if (node.predictor > 13) return Err(Error::InvalidData());
                    weighted |= node.predictor == 6;
                    node.value       = unpack_residual(rstd_try(reader.read(bits, 3)));
                    const auto shift = rstd_try(reader.read(bits, 4));
                    const auto extra = rstd_try(reader.read(bits, 5));
                    if (shift >= 31 || extra >= (1u << (31 - shift)) - 1u)
                        return Err(Error::InvalidData());
                    node.multiplier = (extra + 1) << shift;
                } else {
                    weighted |= property == 16;
                    node.value            = unpack_residual(rstd_try(reader.read(bits, 0)));
                    node.child_or_context = required;
                    required += 2;
                    if (usize(required) > limit) return Err(Error::InvalidData());
                }
                if (nodes.len() == nodes.capacity())
                    rstd_try(work.grow(nodes, rstd::cmp::min(nodes.len(), limit - nodes.len())));
                nodes.push(rstd::move(node));
            }
            rstd_try(reader.finish());
        }
        rstd_try(validate(nodes.as_slice(), work));
        auto code = rstd_try(EntropyCode::read(bits, leaves, work));
        return Ok(PredictionTree { rstd::move(nodes), rstd::move(code), weighted });
    }

private:
    static auto validate(slice<Decision> nodes, Workspace& work) -> JxlResult<empty> {
        if (nodes.len() == usize(1)) return Ok(empty {});
        struct Range {
            int min = -2147483647 - 1;
            int max = 2147483647;
        };
        struct Visit {
            unsigned index {};
            Range    previous;
            bool     right {};
        };
        array<Range, 256> ranges {};
        auto     stack   = rstd_try(work.make<Visit>(rstd::cmp::min(nodes.len(), usize(2048))));
        unsigned current = 0;
        usize    depth {};
        for (;;) {
            if (depth >= stack.len()) return Err(Error::InvalidData());
            const auto& node = nodes[usize(current)];
            if (node.property != 0) {
                auto& range = ranges[usize(node.property - 1)];
                if (node.value < range.min || node.value >= range.max)
                    return Err(Error::InvalidData());
                stack[depth++] = Visit { current, range, false };
                range.min      = node.value + 1;
                current        = node.child_or_context;
                continue;
            }
            for (;;) {
                if (depth == usize()) return Ok(empty {});
                auto&       visit  = stack[depth - usize(1)];
                const auto& parent = nodes[usize(visit.index)];
                auto&       range  = ranges[usize(parent.property - 1)];
                range              = visit.previous;
                if (! visit.right) {
                    visit.right = true;
                    range.max   = parent.value;
                    current     = parent.child_or_context + 1;
                    break;
                }
                --depth;
            }
        }
    }
};

auto magnitude(Wide value) noexcept -> Wide {
    return value < 0 ? -value : value;
}

struct Neighbors {
    Wide w, n, nw, ne, ww, nn, nee;

    static auto at(const Plane& plane, unsigned x, unsigned y) noexcept -> Neighbors {
        const auto  width     = plane.width;
        const auto  index     = usize(y) * usize(width) + usize(x);
        const auto& p         = plane.samples;
        const auto  above     = y ? index - usize(width) : index;
        const auto  west      = x ? p[index - usize(1)] : y ? p[above] : 0;
        const auto  north     = y ? p[above] : west;
        const auto  northeast = y && x + 1 < width ? p[above + usize(1)] : north;
        return { west,
                 north,
                 x && y ? p[above - usize(1)] : west,
                 northeast,
                 x > 1 ? p[index - usize(2)] : west,
                 y > 1 ? p[above - usize(width)] : north,
                 y && x + 2 < width ? p[above + usize(2)] : northeast };
    }

    auto gradient() const noexcept -> Wide { return clamped_gradient(w, n, nw); }

    auto predict(unsigned predictor, Wide weighted) const noexcept -> Wide {
        switch (predictor) {
        case 1: return w;
        case 2: return n;
        case 3: return (w + n) / 2;
        case 4: return magnitude(n - nw) < magnitude(w - nw) ? w : n;
        case 5: return gradient();
        case 6: return weighted;
        case 7: return ne;
        case 8: return nw;
        case 9: return ww;
        case 10: return (w + nw) / 2;
        case 11: return (nw + n) / 2;
        case 12: return (n + ne) / 2;
        case 13: return (6 * n - 2 * nn + 7 * w + ww + nee + 3 * ne + 8) / 16;
        default: return 0;
        }
    }
};

class WeightedPredictor {
    struct Errors {
        int                prediction {};
        array<unsigned, 4> component {};
    };
    Buffer<Errors> rows_;
    array<Wide, 4> estimates_ {};
    Wide           combined_ {};
    usize          current_ {}, above_ {};

    static auto reciprocal(unsigned denominator) noexcept -> unsigned {
        return (1u << 24) / denominator;
    }

    static auto weight(unsigned error, unsigned scale) noexcept -> unsigned {
        unsigned shift = 0;
        for (auto value = Wide(error) + 1; value >= 64; value >>= 1) ++shift;
        return 4 + ((scale * reciprocal((error >> shift) + 1)) >> shift);
    }

public:
    int property {};

    auto init(unsigned width, Workspace& work) -> JxlResult<empty> {
        rows_ = rstd_try(work.make<Errors>((usize(width) + usize(1)) * usize(2)));
        return Ok(empty {});
    }

    auto predict(const PredictorConfig& config,
                 const Neighbors&       p,
                 unsigned               width,
                 unsigned               x,
                 unsigned               y) noexcept -> Wide {
        const auto stride     = usize(width) + usize(1);
        current_              = usize(y & 1u) * stride + usize(x);
        above_                = usize(1u - (y & 1u)) * stride + usize(x);
        const auto& north     = rows_[above_];
        const auto& northwest = rows_[x ? above_ - usize(1) : above_];
        const auto& northeast = rows_[x + 1 < width ? above_ + usize(1) : above_];
        const Wide  w         = x ? rows_[current_ - usize(1)].prediction : 0;
        const Wide  n = north.prediction, nw = northwest.prediction, ne = northeast.prediction;
        Wide        strongest = w;
        if (magnitude(n) > magnitude(strongest)) strongest = n;
        if (magnitude(nw) > magnitude(strongest)) strongest = nw;
        if (magnitude(ne) > magnitude(strongest)) strongest = ne;
        property = static_cast<int>(strongest);

        const auto& c        = config.coefficients;
        estimates_[usize(0)] = 8 * (p.w + p.ne - p.n);
        estimates_[usize(1)] = 8 * p.n - (((w + n + ne) * c[usize(0)]) >> 5);
        estimates_[usize(2)] = 8 * p.w - (((w + n + nw) * c[usize(1)]) >> 5);
        estimates_[usize(3)] =
            8 * p.n - ((nw * c[usize(2)] + n * c[usize(3)] + ne * c[usize(4)] +
                        8 * (p.nn - p.n) * c[usize(5)] + 8 * (p.nw - p.w) * c[usize(6)]) >>
                       5);

        array<unsigned, 4> weights;
        unsigned           total = 0;
        for (usize i {}; i < weights.len(); ++i) {
            const auto error = north.component[i] + northwest.component[i] + northeast.component[i];
            weights[i]       = weight(error, config.weights[i]);
            total += weights[i];
        }
        unsigned shift = 0;
        while (total > 31) {
            ++shift;
            total >>= 1;
        }
        total    = 0;
        Wide sum = 0;
        for (usize i {}; i < weights.len(); ++i) {
            const auto scaled = weights[i] >> shift;
            total += scaled;
            sum += estimates_[i] * scaled;
        }
        combined_ = ((sum + (total >> 1) - 1) * reciprocal(total)) >> 24;
        if (((n ^ w) | (n ^ nw)) <= 0) {
            const auto lo = rstd::cmp::min(p.w, rstd::cmp::min(p.n, p.ne));
            const auto hi = rstd::cmp::max(p.w, rstd::cmp::max(p.n, p.ne));
            combined_     = rstd::cmp::max(lo * 8, rstd::cmp::min(hi * 8, combined_));
        }
        return (combined_ + 3) >> 3;
    }

    void update(int sample) noexcept {
        const Wide actual  = Wide(sample) * 8;
        auto&      current = rows_[current_];
        current.prediction = static_cast<int>(combined_ - actual);
        for (usize i {}; i < estimates_.len(); ++i) {
            const auto distance =
                static_cast<unsigned>((magnitude(estimates_[i] - actual) + 3) >> 3);
            current.component[i] = distance;
            rows_[above_ + usize(1)].component[i] += distance;
        }
    }
};

struct SampleContext {
    unsigned     channel;
    unsigned     group;
    slice<Plane> previous;
    const Plane& plane;
    unsigned     x {}, y {};
    int          last_gradient {};

    auto reference(unsigned property) const -> int {
        auto skip = property / 4;
        for (auto i = previous.len(); i > usize();) {
            const auto& other = previous[--i];
            if (! other.same_layout(plane)) continue;
            if (skip != 0) {
                --skip;
                continue;
            }
            const auto offset = usize(y) * usize(plane.width) + usize(x);
            Wide       value  = other.samples[offset];
            if (property & 2u) {
                auto neighbors = Neighbors::at(other, x, y);
                if (x == 0) neighbors.w = neighbors.nw = 0;
                value -= neighbors.gradient();
            }
            return static_cast<int>((property & 1u) ? value : magnitude(value));
        }
        return 0;
    }

    auto select(slice<Decision> nodes, const Neighbors& p, int error) -> const Decision& {
        const array<int, 16> properties { static_cast<int>(channel),
                                          static_cast<int>(group),
                                          static_cast<int>(y),
                                          static_cast<int>(x),
                                          static_cast<int>(magnitude(p.n)),
                                          static_cast<int>(magnitude(p.w)),
                                          static_cast<int>(p.n),
                                          static_cast<int>(p.w),
                                          static_cast<int>(p.w - last_gradient),
                                          static_cast<int>(p.w + p.n - p.nw),
                                          static_cast<int>(p.w - p.nw),
                                          static_cast<int>(p.nw - p.n),
                                          static_cast<int>(p.n - p.ne),
                                          static_cast<int>(p.n - p.nn),
                                          static_cast<int>(p.w - p.ww),
                                          error };
        last_gradient = properties[usize(9)];
        usize index {};
        for (;;) {
            const auto& node = nodes[index];
            if (! node.property) return node;
            const auto prop  = node.property - 1;
            const int  value = prop < 16 ? properties[usize(prop)] : reference(prop - 16);
            index            = usize(node.child_or_context + (value <= node.value));
        }
    }
};

auto read_plane(Bits&                  bits,
                EntropyReader&         reader,
                const PredictionTree&  tree,
                const PredictorConfig& config,
                Plane&                 plane,
                slice<Plane>           previous,
                unsigned               channel,
                unsigned               group,
                unsigned               distance,
                Workspace&             work) -> JxlResult<empty> {
    plane.samples = rstd_try(work.make<int>(usize(plane.width) * usize(plane.height)));
    WeightedPredictor weighted;
    if (tree.weighted) rstd_try(weighted.init(plane.width, work));
    SampleContext context { channel, group, previous, plane };
    usize         offset {};
    for (context.y = 0; context.y < plane.height; ++context.y) {
        context.last_gradient = 0;
        for (context.x = 0; context.x < plane.width; ++context.x) {
            const auto p = Neighbors::at(plane, context.x, context.y);
            const auto estimate =
                tree.weighted ? weighted.predict(config, p, plane.width, context.x, context.y) : 0;
            const auto& leaf  = context.select(tree.decisions.as_slice(), p, weighted.property);
            const auto  token = rstd_try(reader.read(bits, leaf.child_or_context, distance));
            const Wide  prediction = p.predict(leaf.predictor, estimate) + leaf.value;
            const auto  sample =
                static_cast<int>(prediction + Wide(unpack_residual(token)) * leaf.multiplier);
            plane.samples[offset++] = sample;
            if (tree.weighted) weighted.update(sample);
        }
    }
    return Ok(empty {});
}
} // namespace lijxl
