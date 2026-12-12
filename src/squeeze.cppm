module;
#include <rstd/macro.hpp>
module lijxl:squeeze;
import lijxl;
import :common;
import :predict;
import :planes;

using namespace rstd::prelude;

namespace lijxl
{
struct Squeeze {
    bool     horizontal, in_place;
    unsigned first, count;
};

auto default_squeezes(const Planes& planes, Workspace& work) -> JxlResult<Buffer<Squeeze>> {
    const auto first = planes.meta;
    if (usize(first) >= planes.channels.len()) return Err(Error::InvalidData());
    const auto  count  = static_cast<unsigned>(planes.channels.len().to_primitive()) - first;
    const auto& base   = planes.channels[usize(first)];
    const bool  chroma = count >= 3 && planes.channels[usize(first + 1)].width == base.width &&
                         planes.channels[usize(first + 1)].height == base.height;
    // Each axis stops at the first preview of at most eight samples.
    const auto splits = [](unsigned length) {
        return length <= 8 ? 0u : 32u - u32((length - 1) / 8).leading_zeros().to_primitive();
    };
    auto x = splits(base.width), y = splits(base.height);
    auto script = rstd_try(work.reserve<Squeeze>(usize(x + y + (chroma ? 2 : 0))));
    if (chroma) {
        script.push(Squeeze { true, false, first + 1, 2 });
        script.push(Squeeze { false, false, first + 1, 2 });
    }
    if (base.height >= base.width && y) {
        script.push(Squeeze { false, true, first, count });
        --y;
    }
    while (x || y) {
        if (x) {
            script.push(Squeeze { true, true, first, count });
            --x;
        }
        if (y) {
            script.push(Squeeze { false, true, first, count });
            --y;
        }
    }
    return Ok(rstd::move(script));
}

auto split_planes(const Squeeze& op, Planes& planes, Workspace& work) -> JxlResult<empty> {
    const auto end = op.first + op.count;
    if (usize(end) > planes.channels.len()) return Err(Error::InvalidData());
    if (op.first < planes.meta && (! op.in_place || end > planes.meta))
        return Err(Error::InvalidData());

    const auto offset =
        op.in_place ? end : static_cast<unsigned>(planes.channels.len().to_primitive());
    rstd_try(planes.insert(offset, op.count, work));
    if (op.first < planes.meta) planes.meta += op.count;
    for (unsigned i = 0; i < op.count; ++i) {
        auto& low  = planes.channels[usize(op.first + i)];
        auto& high = planes.channels[usize(offset + i)];
        if (! low.width || ! low.height || low.hshift > 30 || low.vshift > 30)
            return Err(Error::InvalidData());
        auto&      length = op.horizontal ? low.width : low.height;
        auto&      shift  = op.horizontal ? low.hshift : low.vshift;
        const auto pairs  = length / 2;
        length -= pairs;
        if (shift >= 0) ++shift;
        high.width  = op.horizontal ? pairs : low.width;
        high.height = op.horizontal ? low.height : pairs;
        high.hshift = low.hshift;
        high.vshift = low.vshift;
    }
    return Ok(empty {});
}

auto read_squeeze(Bits& bits, Planes& planes, Workspace& work) -> JxlResult<Buffer<Squeeze>> {
    const auto count  = rstd_try(bits.field({ 0, 0 }, { 4, 1 }, { 6, 9 }, { 8, 41 }));
    auto       script = count ? rstd_try(work.reserve<Squeeze>(usize(count)))
                              : rstd_try(default_squeezes(planes, work));
    for (unsigned i = 0; i < count; ++i) {
        const bool horizontal = rstd_try(bits.read(1));
        const bool in_place   = rstd_try(bits.read(1));
        const auto first      = rstd_try(read_channel_index(bits));
        const auto channels   = rstd_try(bits.field({ 0, 1 }, { 0, 2 }, { 0, 3 }, { 4, 4 }));
        script.push(Squeeze { horizontal, in_place, first, channels });
    }
    for (const auto& op : script) rstd_try(split_planes(op, planes, work));
    return Ok(rstd::move(script));
}

auto tendency(Wide previous, Wide average, Wide next) noexcept -> Wide {
    const Wide sign   = previous < next ? -1 : 1;
    const auto before = sign * (previous - average);
    const auto after  = sign * (average - next);
    if (before < 0 || after < 0) return 0;
    // The first sample may round toward the average by half a unit.
    const auto estimate = (4 * before + 3 * after + 6) / 12;
    return sign * rstd::cmp::min(estimate, rstd::cmp::min(2 * before + 1, 2 * after));
}

auto merge_plane(Plane& low, const Plane& high, bool horizontal, Workspace& work)
    -> JxlResult<empty> {
    auto&      shift  = horizontal ? low.hshift : low.vshift;
    auto&      length = horizontal ? low.width : low.height;
    const auto pairs  = horizontal ? high.width : high.height;
    const auto lines  = horizontal ? low.height : low.width;
    if (! shift || low.hshift != high.hshift || low.vshift != high.vshift ||
        lines != (horizontal ? high.height : high.width) || length < pairs || length - pairs > 1)
        return Err(Error::InvalidData());
    if (shift > 0) --shift;
    if (! pairs) return Ok(empty {});

    const auto combined = length + pairs;
    auto       samples  = rstd_try(work.make<int>(usize(combined) * usize(lines)));
    const auto stride   = horizontal ? usize(1) : usize(lines);
    for (usize line {}; line < usize(lines); ++line) {
        auto input    = horizontal ? line * usize(length) : line;
        auto residual = horizontal ? line * usize(pairs) : line;
        auto output   = horizontal ? line * usize(combined) : line;
        Wide previous = low.samples[input];
        for (unsigned i = 0; i < pairs; ++i) {
            const Wide average       = low.samples[input];
            const Wide next          = i + 1 < length ? low.samples[input + stride] : average;
            const Wide diff          = high.samples[residual] + tendency(previous, average, next);
            const Wide first         = average + diff / 2;
            samples[output]          = static_cast<int>(first);
            samples[output + stride] = static_cast<int>(first - diff);
            previous                 = samples[output + stride];
            input += stride;
            residual += stride;
            output += stride * usize(2);
        }
        if (length > pairs) samples[output] = low.samples[input];
    }
    low.samples = rstd::move(samples);
    length      = combined;
    return Ok(empty {});
}

auto undo_squeeze(slice<Squeeze> script, Planes& planes, Workspace& work) -> JxlResult<empty> {
    for (auto remaining = script.len(); remaining > usize();) {
        const auto& op   = script[--remaining];
        const auto  size = static_cast<unsigned>(planes.channels.len().to_primitive());
        if (op.first + 2 * op.count > size) return Err(Error::InvalidData());
        const auto offset = op.in_place ? op.first + op.count : size - op.count;
        for (unsigned i = 0; i < op.count; ++i) {
            auto& low  = planes.channels[usize(op.first + i)];
            auto& high = planes.channels[usize(offset + i)];
            rstd_try(merge_plane(low, high, op.horizontal, work));
            high.samples = {};
        }
        if (op.first < planes.meta) planes.meta -= op.count;
        planes.erase(offset, op.count);
    }
    return Ok(empty {});
}
} // namespace lijxl
