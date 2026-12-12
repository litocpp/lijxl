module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :entropy;
import :predict;
import :planes;
import :transforms;
import :output;
import :filter;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
auto read_samples(Bits&                         bits,
                  const Option<PredictionTree>& global,
                  const Group&                  group,
                  unsigned                      id,
                  Planes&                       planes,
                  usize                         end,
                  Workspace&                    work) -> JxlResult<bool> {
    usize    samples {};
    unsigned distance = 0;
    for (usize i {}; i < end; ++i) {
        const auto& plane = planes.channels[i];
        if (! plane.width || ! plane.height) continue;
        const auto size = usize(plane.width) * usize(plane.height);
        if (size > usize::MAX - samples) return Err(Error::LimitExceeded());
        samples += size;
        distance = rstd::cmp::max(distance, plane.width);
    }
    if (! distance) return Ok(false);

    Option<PredictionTree> local;
    if (! group.use_global) {
        const auto limit = rstd::min(samples.saturating_add(usize(1024)), usize(1u << 20));
        local            = Some(rstd_try(PredictionTree::read(bits, limit, work)));
    } else if (global.is_none()) {
        return Err(Error::InvalidData());
    }
    const auto& tree   = group.use_global ? *global : *local;
    auto        reader = rstd_try(EntropyReader::begin(bits, tree.code, work, samples));
    for (usize i {}; i < end; ++i) {
        auto& plane = planes.channels[i];
        if (! plane.width || ! plane.height) continue;
        const auto previous = planes.channels.as_slice().subslice(usize(), i);
        rstd_try(read_plane(bits,
                            reader,
                            tree,
                            group.config,
                            plane,
                            previous,
                            static_cast<unsigned>(i.to_primitive()),
                            id,
                            distance,
                            work));
    }
    rstd_try(reader.finish());
    return Ok(true);
}

auto finish_section(Bits& bits, bool padded = false) -> JxlResult<empty> {
    rstd_try(bits.align());
    if (! padded && bits.remaining() != usize()) return Err(Error::InvalidData());
    for (auto byte : rstd_try(bits.take_bytes(bits.remaining() / usize(8)))) {
        if (byte != u8()) return Err(Error::InvalidData());
    }
    return Ok(empty {});
}

struct Region {
    usize    channel;
    unsigned left, top, width, height;

    auto copy(const Plane& source, Plane& target) const -> JxlResult<empty> {
        if (source.width != width || source.height != height || source.hshift != target.hshift ||
            source.vshift != target.vshift)
            return Err(Error::InvalidData());
        for (unsigned y = 0; y < height; ++y) {
            const auto start = usize(top + y) * usize(target.width) + usize(left);
            rstd::slice_::copy_from_slice(
                target.samples.deref_mut().subslice(start, usize(width)),
                source.samples.as_slice().subslice(usize(y) * usize(width), usize(width)));
        }
        return Ok(empty {});
    }
};

struct Tiles {
    const Header&                 header;
    const Frame&                  frame;
    const Option<PredictionTree>& tree;
    const Group&                  global;
    Planes&                       full;
    usize                         first;
    Workspace&                    work;
    licolor::PixelViewMut         output;
    Buffer<Region>                regions;

    auto decode_tile(slice<u8> section, unsigned id, bool direct) -> JxlResult<empty> {
        if (regions.is_empty()) {
            if (! section.is_empty()) return Err(Error::InvalidData());
            return Ok(empty {});
        }
        auto tile =
            rstd_try(Planes::make(static_cast<unsigned>(regions.len().to_primitive()), work));
        for (usize i {}; i < regions.len(); ++i) {
            const auto& region = regions[i];
            const auto& parent = full.channels[region.channel];
            tile.channels[i] =
                Plane { region.width, region.height, {}, parent.hshift, parent.vshift };
        }
        Bits       bits(section);
        const auto local = rstd_try(Group::read(bits, tile, work));
        rstd_try(read_samples(bits, tree, local, id, tile, tile.channels.len(), work));
        rstd_try(finish_section(bits));

        const auto depth = header.bits_per_sample.to_primitive();
        rstd_try(local.undo(tile, depth, work));
        if (tile.channels.len() != regions.len()) return Err(Error::InvalidData());
        if (direct) {
            rstd_try(global.undo_tile(tile, full, depth, work));
            return write_planes(tile.channels.as_slice(),
                                regions[usize()].left,
                                regions[usize()].top,
                                header,
                                output);
        }
        for (usize i {}; i < regions.len(); ++i) {
            const auto& region = regions[i];
            rstd_try(region.copy(tile.channels[i], full.channels[region.channel]));
        }
        return Ok(empty {});
    }

    auto decode_pass(bool dc, unsigned pass, bool direct) -> JxlResult<empty> {
        const auto& grid    = frame.grid;
        const auto  columns = dc ? (grid.groups_x + 7) / 8 : grid.groups_x;
        const auto  count   = dc ? grid.dc_groups : grid.groups_x * grid.groups_y;
        const auto  dim     = dc ? grid.group_dim * 8 : grid.group_dim;
        const auto  start   = dc ? 1u : grid.first_group() + pass * count;
        // Stream IDs also reserve slots for VarDCT DC, AC metadata and 17 quantization tables.
        const auto stream = dc ? 1 + grid.dc_groups : 18 + 3 * grid.dc_groups + pass * count;
        for (unsigned index = 0; index < count; ++index) {
            regions.clear();
            for (auto c = first; c < full.channels.len(); ++c) {
                const auto& p = full.channels[c];
                if (! p.width || ! p.height) continue;
                const auto shift = rstd::min(p.hshift, p.vshift);
                if (dc != (shift >= 3) || (! dc && grid.passes.by_shift[usize(shift)] != pass))
                    continue;
                const auto w = dim >> p.hshift, h = dim >> p.vshift;
                const auto x = index % columns * w, y = index / columns * h;
                if (x >= p.width || y >= p.height) continue;
                regions.push(
                    Region { c, x, y, rstd::min(w, p.width - x), rstd::min(h, p.height - y) });
            }
            rstd_try(decode_tile(frame.sections[usize(start + index)], stream + index, direct));
        }
        return Ok(empty {});
    }

    auto decode(bool direct) -> JxlResult<empty> {
        const auto& grid = frame.grid;
        if (! frame.sections[usize(1 + grid.dc_groups)].is_empty())
            return Err(Error::InvalidData());
        for (auto c = first; c < full.channels.len(); ++c) {
            auto& p = full.channels[c];
            if (! p.width || ! p.height) continue;
            if (p.hshift < 0 || p.vshift < 0) return Err(Error::InvalidData());
            const auto dc  = rstd::min(p.hshift, p.vshift) >= 3;
            const auto dim = dc ? grid.group_dim * 8 : grid.group_dim;
            if (! (dim >> rstd::cmp::max(p.hshift, p.vshift))) return Err(Error::InvalidData());
            if (! direct) p.samples = rstd_try(work.make<int>(usize(p.width) * usize(p.height)));
        }
        regions = rstd_try(work.reserve<Region>(full.channels.len() - first));
        rstd_try(decode_pass(true, 0, direct));
        for (unsigned pass = 0; pass < grid.passes.count; ++pass)
            rstd_try(decode_pass(false, pass, direct));
        return Ok(empty {});
    }
};
} // namespace

auto decode_modular(const Frame&          frame,
                    const Header&         header,
                    licolor::PixelViewMut output,
                    Workspace&            work) -> JxlResult<empty> {
    const auto width      = header.coded_width().to_primitive();
    const auto height     = header.coded_height().to_primitive();
    const auto components = (header.grayscale ? 1u : 3u) + unsigned(header.alpha);
    Bits       bits(frame.sections[usize()]);
    if (! rstd_try(bits.read(1))) {
        // Modular without XYB ignores DC weights. Check all three positive binary16 values.
        for (unsigned c = 0; c < 3; ++c) {
            if (rstd_try(bits.read_f16()) / 128.0f < 1e-8f) return Err(Error::InvalidData());
        }
    }
    Option<PredictionTree> tree;
    if (rstd_try(bits.read(1))) {
        const auto samples = rstd::uint64_t(width) * height * components;
        const auto limit   = rstd::cmp::min(rstd::uint64_t(1u << 22), 1024 + samples / 16);
        tree               = Some(rstd_try(PredictionTree::read(bits, usize(limit), work)));
    }
    auto full = rstd_try(Planes::make(components, work));
    for (auto& p : full.channels) {
        p.width  = width;
        p.height = height;
    }
    const auto global = rstd_try(Group::read(bits, full, work));
    usize      first(full.meta);
    while (first < full.channels.len()) {
        const auto& p = full.channels[first];
        if (p.width > frame.grid.group_dim || p.height > frame.grid.group_dim) break;
        ++first;
    }
    const bool has_samples = rstd_try(read_samples(bits, tree, global, 0, full, first, work));
    if (frame.sections.len() == usize(1)) {
        if (first != full.channels.len()) return Err(Error::InvalidData());
        rstd_try(finish_section(bits));
    } else {
        // Streaming encoders can pad LF Global or leave an unused tree when there are no samples.
        if (has_samples) rstd_try(finish_section(bits, true));
        const bool direct =
            ! frame.filter.enabled() && global.independent_tiles() && first == usize(full.meta);
        Tiles tiles { header, frame, tree, global, full, first, work, output, {} };
        rstd_try(tiles.decode(direct));
        if (direct) return Ok(empty {});
    }
    rstd_try(global.undo(full, header.bits_per_sample.to_primitive(), work));
    const auto              planes = full.channels.as_slice();
    Buffer<array<float, 3>> colors;
    if (frame.filter.enabled())
        colors = rstd_try(filter_colors(planes, header, frame.filter, work));
    return write_planes(planes, 0, 0, header, output, colors.as_slice());
}
} // namespace lijxl
