module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :entropy;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
struct Transform {
    unsigned first {};
    unsigned rct {};
    unsigned palette_channels {};
    unsigned palette_index {};
};

struct Group {
    bool              use_global {};
    PredictorConfig   config;
    unsigned          channels {};
    Buffer<Transform> transforms;
    Buffer<Plane>     palettes;
};

auto read_group(Bits& bits, unsigned components, Workspace& work) -> JxlResult<Group> {
    Group group;
    group.use_global = rstd_try(bits.read(1)) != 0;
    group.config     = rstd_try(PredictorConfig::read(bits));
    group.channels   = components;
    const auto count = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 4, 2 }, { 8, 18 }));
    group.transforms = rstd_try(work.make<Transform>(usize(count)));
    group.palettes   = rstd_try(work.reserve<Plane>(usize(count)));
    for (auto& transform : group.transforms) {
        const auto kind = rstd_try(bits.read(2));
        if (kind == 3) return Err(Error::InvalidData());
        if (kind == 2) return Err(Error::Unsupported());
        const auto first = rstd_try(bits.field({ 3, 0 }, { 6, 8 }, { 10, 72 }, { 13, 1096 }));
        const auto meta  = static_cast<unsigned>(group.palettes.len().to_primitive());
        if (first < meta) return Err(Error::Unsupported());
        if (first - meta >= group.channels) return Err(Error::InvalidData());
        transform.first      = first - meta;
        const auto available = group.channels - transform.first;
        if (kind == 0) {
            transform.rct = rstd_try(bits.field({ 0, 6 }, { 2, 0 }, { 4, 2 }, { 6, 10 }));
            if (transform.rct >= 42 || available < 3) return Err(Error::InvalidData());
        } else {
            const auto channels = rstd_try(bits.field({ 0, 1 }, { 0, 3 }, { 0, 4 }, { 13, 1 }));
            if (channels > available) return Err(Error::InvalidData());
            const auto colors =
                rstd_try(bits.field({ 8, 0 }, { 10, 256 }, { 12, 1280 }, { 16, 5376 }));
            const auto deltas = rstd_try(bits.field({ 0, 0 }, { 8, 1 }, { 10, 257 }, { 16, 1281 }));
            const auto predictor = rstd_try(bits.read(4));
            if (predictor > 13) return Err(Error::InvalidData());
            if (deltas || predictor || ! colors) return Err(Error::Unsupported());
            group.channels -= channels - 1;
            transform.palette_index    = meta;
            transform.palette_channels = channels;
            group.palettes.push(Plane { colors, channels, {} });
        }
    }
    // Each transform prepends its palette to the channel list.
    const auto palettes = group.palettes.len();
    for (usize i {}; i < palettes / usize(2); ++i)
        rstd::mem::swap(group.palettes[i], group.palettes[palettes - i - usize(1)]);
    return Ok(rstd::move(group));
}

using Planes = array<Plane, 4>;

auto read_samples(Bits&                         bits,
                  const Option<PredictionTree>& global,
                  Group&                        group,
                  unsigned                      id,
                  unsigned                      width,
                  unsigned                      height,
                  Planes&                       planes,
                  Workspace&                    work) -> JxlResult<empty> {
    usize samples  = usize(width) * usize(height) * usize(group.channels);
    auto  distance = width;
    for (const auto& palette : group.palettes) {
        samples += usize(palette.width) * usize(palette.height);
        distance = rstd::cmp::max(distance, palette.width);
    }
    if (samples == usize()) return Ok(empty {});

    Option<PredictionTree> local;
    if (! group.use_global) {
        const auto limit = rstd::cmp::min(samples + usize(1024), usize(1u << 20));
        local            = Some(rstd_try(PredictionTree::read(bits, limit, work)));
    } else if (global.is_none()) {
        return Err(Error::InvalidData());
    }
    const auto& tree    = group.use_global ? *global : *local;
    auto        reader  = rstd_try(EntropyReader::begin(bits, tree.code, work, samples));
    unsigned    channel = 0;
    for (usize i {}; i < group.palettes.len(); ++i) {
        const auto previous = group.palettes.as_slice().subslice(usize(), i);
        rstd_try(read_plane(bits,
                            reader,
                            tree,
                            group.config,
                            group.palettes[i],
                            previous,
                            channel++,
                            id,
                            distance,
                            work));
    }
    if (width) {
        for (usize i {}; i < usize(group.channels); ++i) {
            auto& plane         = planes[i];
            plane.width         = width;
            plane.height        = height;
            const auto previous = planes.as_slice().subslice(usize(), i);
            rstd_try(read_plane(
                bits, reader, tree, group.config, plane, previous, channel++, id, distance, work));
        }
    }
    return reader.finish();
}

using Pixel = array<int, 4>;

void undo_rct(Pixel& pixel, const Transform& transform) {
    const auto first = usize(transform.first);
    const auto type  = transform.rct % 7;
    const auto order = transform.rct / 7;
    Wide       a = pixel[first], b = pixel[first + usize(1)], c = pixel[first + usize(2)];
    if (type == 6) {
        const auto middle = static_cast<int>(a - (c >> 1));
        const auto blue   = static_cast<int>(middle - (b >> 1));
        a                 = blue + b;
        b                 = middle + c;
        c                 = blue;
    } else {
        if (type & 1) c = static_cast<int>(c + a);
        if (type / 2 == 1) b += a;
        if (type / 2 == 2) b += static_cast<int>(a + c) >> 1;
    }
    pixel[first + usize(order % 3)]                   = static_cast<int>(a);
    pixel[first + usize((order + 1 + order / 3) % 3)] = static_cast<int>(b);
    pixel[first + usize((order + 2 - order / 3) % 3)] = static_cast<int>(c);
}

auto palette_value(const Plane& palette, unsigned index, unsigned component, unsigned depth)
    -> int {
    if (index < palette.width)
        return palette.samples[usize(component) * usize(palette.width) + usize(index)];
    if (component >= 3) return 0;
    index -= palette.width;
    const auto peak = (1u << depth) - 1;
    if (index < 64) {
        const auto level = (index >> (2 * component)) & 3;
        return static_cast<int>((level * peak >> 2) + (1u << (depth - 3)));
    }
    const auto divisor = component == 0 ? 1u : component == 1 ? 5u : 25u;
    const auto level   = (index - 64) / divisor % 5;
    return static_cast<int>(level * peak >> 2);
}

auto invert(const Group& group, Pixel& pixel, unsigned depth) -> JxlResult<empty> {
    auto channels = group.channels;
    for (usize i = group.transforms.len(); i > usize();) {
        const auto& transform = group.transforms[--i];
        const auto  count     = transform.palette_channels;
        if (! count) {
            undo_rct(pixel, transform);
            continue;
        }
        const auto& palette =
            group.palettes[group.palettes.len() - usize(transform.palette_index + 1)];
        const auto first = transform.first;
        auto       index = pixel[usize(first)];
        if (count == 1) index = rstd::cmp::min(rstd::cmp::max(index, 0), int(palette.width - 1));
        if (index < 0) return Err(Error::Unsupported());
        for (auto c = channels; c > first + 1; --c)
            pixel[usize(c + count - 2)] = pixel[usize(c - 1)];
        for (unsigned c = 0; c < count; ++c)
            pixel[usize(first + c)] =
                palette_value(palette, static_cast<unsigned>(index), c, depth);
        channels += count - 1;
    }
    return Ok(empty {});
}

auto write_group(const Planes&         planes,
                 const Group&          global,
                 const Group&          local,
                 unsigned              components,
                 unsigned              depth,
                 unsigned              left,
                 unsigned              top,
                 licolor::PixelViewMut output) -> JxlResult<empty> {
    const auto& first = planes[usize()];
    usize       index {};
    for (unsigned y = 0; y < first.height; ++y) {
        auto dest = usize(top + y) * output.stride + usize(left) * usize(components * (depth / 8));
        for (unsigned x = 0; x < first.width; ++x, ++index) {
            Pixel pixel {};
            for (usize c {}; c < usize(local.channels); ++c) pixel[c] = planes[c].samples[index];
            rstd_try(invert(local, pixel, depth));
            if (&local != &global) rstd_try(invert(global, pixel, depth));
            for (usize c {}; c < usize(components); ++c) {
                const auto sample = rstd::cmp::min(rstd::cmp::max(pixel[c], 0), (1 << depth) - 1);
                if (depth == 16) output.bytes[dest++] = u8(sample >> 8);
                output.bytes[dest++] = u8(sample & 255);
            }
        }
    }
    return Ok(empty {});
}

auto finish_section(Bits& bits) -> JxlResult<empty> {
    rstd_try(bits.align());
    if (bits.remaining() != usize()) return Err(Error::InvalidData());
    return Ok(empty {});
}
} // namespace

auto decode_modular(const Frame&          frame,
                    const Header&         header,
                    licolor::PixelViewMut output,
                    Workspace&            work) -> JxlResult<empty> {
    const auto width      = header.width.to_primitive();
    const auto height     = header.height.to_primitive();
    const auto depth      = header.bits_per_sample.to_primitive();
    const auto components = (header.grayscale ? 1u : 3u) + unsigned(header.alpha);
    Bits       bits(frame.sections[usize()]);
    if (! rstd_try(bits.read(1))) return Err(Error::Unsupported());
    Option<PredictionTree> tree;
    if (rstd_try(bits.read(1))) {
        const auto samples = rstd::uint64_t(width) * height * components;
        const auto limit   = rstd::cmp::min(rstd::uint64_t(1u << 22), 1024 + samples / 16);
        tree               = Some(rstd_try(PredictionTree::read(bits, usize(limit), work)));
    }
    auto       global = rstd_try(read_group(bits, components, work));
    const bool single = frame.sections.len() == usize(1);
    Planes     planes {};
    rstd_try(
        read_samples(bits, tree, global, 0, single ? width : 0, single ? height : 0, planes, work));
    if (single) {
        rstd_try(finish_section(bits));
        return write_group(planes, global, global, components, depth, 0, 0, output);
    }
    // Streaming encoders can pad LF Global or emit an unused local tree when no planes are present.
    if (! global.palettes.is_empty()) {
        rstd_try(bits.align());
        for (auto byte : rstd_try(bits.take_bytes(bits.remaining() / usize(8)))) {
            if (byte != u8()) return Err(Error::InvalidData());
        }
    }

    // No low-resolution planes or high-frequency metadata are present without Squeeze or VarDCT.
    const auto& grid  = frame.grid;
    const auto  start = usize(grid.first_group());
    for (usize i(1); i < start; ++i) {
        if (! frame.sections[i].is_empty()) return Err(Error::InvalidData());
    }
    for (unsigned gy = 0; gy < grid.groups_y; ++gy) {
        for (unsigned gx = 0; gx < grid.groups_x; ++gx) {
            const auto index = gy * grid.groups_x + gx;
            Bits       section(frame.sections[start + usize(index)]);
            auto       local = rstd_try(read_group(section, global.channels, work));
            const auto left = gx * grid.group_dim, top = gy * grid.group_dim;
            const auto w = rstd::cmp::min(width - left, grid.group_dim);
            const auto h = rstd::cmp::min(height - top, grid.group_dim);
            // Stream IDs reserve slots for three DC streams per DC group and 17 quantization tables.
            const auto id = 18 + 3 * grid.dc_groups + index;
            Planes     tile {};
            rstd_try(read_samples(section, tree, local, id, w, h, tile, work));
            rstd_try(finish_section(section));
            rstd_try(write_group(tile, global, local, components, depth, left, top, output));
        }
    }
    return Ok(empty {});
}
} // namespace lijxl
