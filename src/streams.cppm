module;
#include <rstd/macro.hpp>
module lijxl:streams;
import lijxl;
import :common;
import :entropy;
import :predict;
import :planes;
import :channels;
import :transforms;
import :output;

using namespace rstd::prelude;

namespace lijxl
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

auto read_modular_stream(Bits&                         bits,
                         const Option<PredictionTree>& tree,
                         unsigned                      id,
                         Planes&                       planes,
                         unsigned                      depth,
                         Workspace&                    work) -> JxlResult<empty> {
    const auto count = planes.channels.len();
    if (count == usize()) return Ok(empty {});
    const auto group = rstd_try(Group::read(bits, planes, work));
    rstd_try(read_samples(bits, tree, group, id, planes, planes.channels.len(), work));
    rstd_try(group.undo(planes, depth, work));
    if (planes.channels.len() != count) return Err(Error::InvalidData());
    return Ok(empty {});
}

struct ModularImage {
    Option<PredictionTree> tree;
    Group                  global;
    Planes                 full;
    usize                  first {};
    bool                   has_samples {};

    static auto read(Bits& bits, const Frame& frame, Workspace& work) -> JxlResult<ModularImage> {
        const auto&  header = frame.metadata.header;
        const auto   width  = header.coded_width().to_primitive();
        const auto   height = header.coded_height().to_primitive();
        const auto   colors = frame.color_planes();
        const auto   extra  = static_cast<unsigned>(frame.metadata.extra.len().to_primitive());
        ModularImage image;
        if (rstd_try(bits.read(1))) {
            const auto pixels =
                rstd::cmp::min(rstd::uint64_t(1u << 26), rstd::uint64_t(width) * height);
            const auto samples = pixels * (colors + extra);
            const auto limit   = rstd::cmp::min(rstd::uint64_t(1u << 22), 1024 + samples / 16);
            image.tree         = Some(rstd_try(PredictionTree::read(bits, usize(limit), work)));
        }
        const auto first_extra = frame.modular ? colors : 0u;
        const auto components  = first_extra + extra;
        if (! components) return Ok(rstd::move(image));
        image.full = rstd_try(Planes::make(components, work));
        for (unsigned c = 0; c < first_extra; ++c)
            image.full.channels[usize(c)] = color_layout(frame, usize(c));
        for (unsigned c = 0; c < extra; ++c)
            image.full.channels[usize(first_extra + c)] = rstd_try(extra_layout(frame, usize(c)));
        image.global = rstd_try(Group::read(bits, image.full, work));
        image.first  = usize(image.full.meta);
        while (image.first < image.full.channels.len()) {
            const auto& p = image.full.channels[image.first];
            if (p.width > frame.grid.group_dim || p.height > frame.grid.group_dim) break;
            ++image.first;
        }
        image.has_samples = rstd_try(
            read_samples(bits, image.tree, image.global, 0, image.full, image.first, work));
        return Ok(rstd::move(image));
    }

    auto restore(unsigned depth, Workspace& work) -> JxlResult<empty> {
        return global.undo(full, depth, work);
    }
};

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
    const Frame&                  frame;
    ModularImage&                 image;
    Workspace&                    work;
    Option<licolor::PixelViewMut> output {};
    Buffer<Region>                regions {};
    OutputWindow                  window {};

    auto decode_tile(Bits& bits, unsigned id) -> JxlResult<empty> {
        if (regions.is_empty()) return Ok(empty {});
        auto tile =
            rstd_try(Planes::make(static_cast<unsigned>(regions.len().to_primitive()), work));
        for (usize i {}; i < regions.len(); ++i) {
            const auto& region = regions[i];
            const auto& parent = image.full.channels[region.channel];
            tile.channels[i] =
                Plane { region.width, region.height, {}, parent.hshift, parent.vshift };
        }
        const auto depth = frame.metadata.header.bits_per_sample.to_primitive();
        rstd_try(read_modular_stream(bits, image.tree, id, tile, depth, work));
        if (output.is_some()) {
            rstd_try(image.global.undo_tile(tile, image.full, depth, work));
            return write_planes(tile.channels.as_slice(),
                                regions[usize()].left,
                                regions[usize()].top,
                                frame.metadata.header,
                                *output,
                                window);
        }
        for (usize i {}; i < regions.len(); ++i) {
            const auto& region = regions[i];
            rstd_try(region.copy(tile.channels[i], image.full.channels[region.channel]));
        }
        return Ok(empty {});
    }

    auto read(Bits& bits, bool dc, unsigned pass, unsigned index) -> JxlResult<empty> {
        const auto& grid    = frame.grid;
        const auto  columns = dc ? (grid.groups_x + 7) / 8 : grid.groups_x;
        const auto  count   = dc ? grid.dc_groups : grid.groups_x * grid.groups_y;
        const auto  dim     = dc ? grid.group_dim * 8 : grid.group_dim;
        // Stream IDs also reserve slots for VarDCT DC, AC metadata and 17 quantization tables.
        const auto stream = dc ? 1 + grid.dc_groups : 18 + 3 * grid.dc_groups + pass * count;
        regions.clear();
        for (auto c = image.first; c < image.full.channels.len(); ++c) {
            const auto& p = image.full.channels[c];
            if (! p.width || ! p.height) continue;
            const auto shift = rstd::min(p.hshift, p.vshift);
            if (dc != (shift >= 3) || (! dc && grid.passes.by_shift[usize(shift)] != pass))
                continue;
            const auto w = dim >> p.hshift, h = dim >> p.vshift;
            const auto x = index % columns * w, y = index / columns * h;
            if (x >= p.width || y >= p.height) continue;
            regions.push(Region { c, x, y, rstd::min(w, p.width - x), rstd::min(h, p.height - y) });
        }
        return decode_tile(bits, stream + index);
    }

    auto prepare(bool allocate = true) -> JxlResult<empty> {
        const auto& grid = frame.grid;
        for (auto c = image.first; c < image.full.channels.len(); ++c) {
            auto& p = image.full.channels[c];
            if (! p.width || ! p.height) continue;
            if (p.hshift < 0 || p.vshift < 0) return Err(Error::InvalidData());
            const auto dc  = rstd::min(p.hshift, p.vshift) >= 3;
            const auto dim = dc ? grid.group_dim * 8 : grid.group_dim;
            if (! (dim >> rstd::cmp::max(p.hshift, p.vshift))) return Err(Error::InvalidData());
            if (allocate && output.is_none())
                p.samples = rstd_try(work.make<int>(usize(p.width) * usize(p.height)));
        }
        regions = rstd_try(work.reserve<Region>(image.full.channels.len() - image.first));
        return Ok(empty {});
    }
};
} // namespace lijxl
