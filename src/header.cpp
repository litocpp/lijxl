module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :entropy;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
auto read_enum(Bits& bits) -> JxlResult<unsigned> {
    return bits.field({ 0, 0 }, { 0, 1 }, { 4, 2 }, { 6, 18 });
}

auto read_varint(Bits& bits) -> JxlResult<rstd::uint64_t> {
    const auto selector = rstd_try(bits.read(2));
    if (selector == 0) return Ok(rstd::uint64_t {});
    if (selector == 1) return Ok(rstd::uint64_t(1 + rstd_try(bits.read(4))));
    if (selector == 2) return Ok(rstd::uint64_t(17 + rstd_try(bits.read(8))));
    rstd::uint64_t value = rstd_try(bits.read(12));
    for (unsigned shift = 12; shift < 64 && rstd_try(bits.read(1)); shift += 8) {
        const auto part = rstd_try(bits.read(shift == 60 ? 4 : 8));
        value |= rstd::uint64_t(part) << shift;
    }
    return Ok(value);
}

auto skip_extensions(Bits& bits) -> JxlResult<empty> {
    auto  mask = rstd_try(read_varint(bits));
    usize length {};
    while (mask != 0) {
        const auto count = rstd_try(read_varint(bits));
        if (count > (usize::MAX - length).to_primitive()) return Err(Error::InvalidData());
        length += usize(static_cast<rstd::size_t>(count));
        mask &= mask - 1;
    }
    return bits.skip(length);
}

auto skip_name(Bits& bits) -> JxlResult<empty> {
    const auto bytes = rstd_try(bits.field({ 0, 0 }, { 4, 0 }, { 5, 16 }, { 10, 48 }));
    return bits.skip(usize(bytes * 8));
}

struct Size {
    unsigned width, height;
};

auto read_size(Bits& bits) -> JxlResult<Size> {
    const auto small     = rstd_try(bits.read(1));
    auto       dimension = [&]() -> JxlResult<unsigned> {
        if (small) return Ok((rstd_try(bits.read(5)) + 1) * 8);
        return bits.field(dimension_fields);
    };
    const auto height = rstd_try(dimension());
    const auto ratio  = rstd_try(bits.read(3));
    if (ratio == 0) return Ok(Size { rstd_try(dimension()), height });
    constexpr array<unsigned, 7> numerators { 1u, 6u, 4u, 3u, 16u, 5u, 2u };
    constexpr array<unsigned, 7> denominators { 1u, 5u, 3u, 2u, 9u, 4u, 1u };
    const auto                   i     = usize(ratio - 1);
    const auto                   width = rstd::uint64_t(height) * numerators[i] / denominators[i];
    if (width > (1u << 30)) return Err(Error::LimitExceeded());
    return Ok(Size { static_cast<unsigned>(width), height });
}

auto read_depth(Bits& bits) -> JxlResult<unsigned> {
    if (rstd_try(bits.read(1))) return Err(Error::Unsupported());
    const auto depth = rstd_try(bits.field({ 0, 8 }, { 0, 10 }, { 0, 12 }, { 6, 1 }));
    if (depth > 31) return Err(Error::InvalidData());
    if (depth != 8 && depth != 16) return Err(Error::Unsupported());
    return Ok(depth);
}

auto read_alpha(Bits& bits, unsigned depth) -> JxlResult<empty> {
    if (rstd_try(bits.read(1))) {
        if (depth != 8) return Err(Error::Unsupported());
        return Ok(empty {});
    }
    if (rstd_try(read_enum(bits)) != 0) return Err(Error::Unsupported());
    if (rstd_try(read_depth(bits)) != depth) return Err(Error::Unsupported());
    if (rstd_try(bits.read(2)) != 0) return Err(Error::Unsupported());
    rstd_try(skip_name(bits));
    if (rstd_try(bits.read(1))) return Err(Error::Unsupported());
    return Ok(empty {});
}

auto read_grayscale(Bits& bits) -> JxlResult<bool> {
    if (rstd_try(bits.read(1))) return Ok(false);
    if (rstd_try(bits.read(1))) return Err(Error::Unsupported()); // Embedded ICC profile.
    const auto space = rstd_try(read_enum(bits));
    if (space > 1) return Err(Error::Unsupported());
    if (rstd_try(read_enum(bits)) != 1) return Err(Error::Unsupported()); // D65.
    if (space == 0 && rstd_try(read_enum(bits)) != 1) return Err(Error::Unsupported());
    if (rstd_try(bits.read(1)) || rstd_try(read_enum(bits)) != 13) return Err(Error::Unsupported());
    if (rstd_try(read_enum(bits)) > 3) return Err(Error::InvalidData());
    return Ok(space == 1);
}

auto read_image_fields(Bits& bits, Metadata& metadata) -> JxlResult<empty> {
    const bool more = rstd_try(bits.read(1)) != 0;
    if (more) {
        if (rstd_try(bits.read(3))) return Err(Error::Unsupported()); // Orientation.
        if (rstd_try(bits.read(1))) rstd_try(read_size(bits));
        if (rstd_try(bits.read(1)) || rstd_try(bits.read(1))) return Err(Error::Unsupported());
    }

    const auto depth                = rstd_try(read_depth(bits));
    metadata.header.bits_per_sample = u8(depth);
    rstd_try(bits.skip(usize(1))); // 16-bit working buffer hint.
    const auto extra = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 4, 2 }, { 12, 1 }));
    if (extra > 1) return Err(Error::Unsupported());
    if (extra == 1) rstd_try(read_alpha(bits, depth));
    metadata.header.alpha     = extra == 1;
    metadata.xyb              = rstd_try(bits.read(1)) != 0;
    metadata.header.grayscale = rstd_try(read_grayscale(bits));
    if (more && ! rstd_try(bits.read(1))) return Err(Error::Unsupported()); // Tone mapping.
    return skip_extensions(bits);
}

auto permutation_context(unsigned value) -> unsigned {
    return rstd::min(7u, 32u - u32(value).leading_zeros().to_primitive());
}

auto read_section_ids(Bits& bits, unsigned count, Workspace& work) -> JxlResult<Buffer<unsigned>> {
    auto       code   = rstd_try(EntropyCode::read(bits, 8, work));
    auto       reader = rstd_try(EntropyReader::begin(bits, code, work, usize(count + 1)));
    const auto end    = rstd_try(reader.read(bits, permutation_context(count)));
    if (end > count) return Err(Error::InvalidData());

    auto ids       = rstd_try(work.make<unsigned>(usize(count)));
    auto available = rstd_try(work.make<unsigned>(usize(count + 1)));
    // Fenwick counts select the nth unused physical section for each logical id.
    for (unsigned i = 1; i <= count; ++i) available[usize(i)] = i & -i;
    const auto top_bit  = 1u << (31u - u32(count).leading_zeros().to_primitive());
    unsigned   previous = 0;
    for (unsigned id = 0; id < count; ++id) {
        unsigned rank = 0;
        if (id < end) rank = rstd_try(reader.read(bits, permutation_context(previous)));
        if (rank >= count - id) return Err(Error::InvalidData());
        previous          = rank;
        unsigned position = 0;
        for (unsigned step = top_bit; step != 0; step >>= 1) {
            const auto next = position + step;
            if (next <= count && available[usize(next)] <= rank) {
                rank -= available[usize(next)];
                position = next;
            }
        }
        ids[usize(position)] = id;
        for (unsigned i = position + 1; i <= count; i += i & -i) --available[usize(i)];
    }
    rstd_try(reader.finish());
    return Ok(rstd::move(ids));
}

auto read_sections(Bits& bits, unsigned count, Workspace& work) -> JxlResult<Buffer<slice<u8>>> {
    const auto permuted = rstd_try(bits.read(1));
    if (bits.remaining() < usize(12 * count)) return Err(Error::UnexpectedEof());
    Option<Buffer<unsigned>> ids;
    if (permuted) ids = Some(rstd_try(read_section_ids(bits, count, work)));
    rstd_try(bits.align());
    auto sizes = rstd_try(work.make<unsigned>(usize(count)));
    for (auto& size : sizes) {
        size = rstd_try(bits.field(section_fields));
    }
    rstd_try(bits.align());
    auto sections = rstd_try(work.make<slice<u8>>(usize(count)));
    for (usize i {}; i < sizes.len(); ++i) {
        const auto id = ids.is_some() ? usize((*ids)[i]) : i;
        sections[id]  = rstd_try(bits.take_bytes(usize(sizes[i])));
    }
    return Ok(rstd::move(sections));
}

auto read_group_dim(Bits& bits, bool alpha) -> JxlResult<unsigned> {
    if (rstd_try(bits.read(1))) return Err(Error::Unsupported()); // Default frame uses VarDCT.
    if (rstd_try(bits.read(2)) != 0 || ! rstd_try(bits.read(1))) return Err(Error::Unsupported());
    const auto flags = rstd_try(read_varint(bits));
    if (flags & ~rstd::uint64_t(128)) return Err(Error::Unsupported());
    if (rstd_try(bits.read(1))) return Err(Error::Unsupported());             // YCbCr.
    if (rstd_try(bits.read(alpha ? 4 : 2))) return Err(Error::Unsupported()); // Upsampling.
    const auto group_dim = 128u << rstd_try(bits.read(2));
    if (rstd_try(bits.read(2)) != 0) return Err(Error::Unsupported());        // Multiple passes.
    if (rstd_try(bits.read(1))) return Err(Error::Unsupported());             // Crop.
    if (rstd_try(bits.read(alpha ? 4 : 2))) return Err(Error::Unsupported()); // Blending.
    if (! rstd_try(bits.read(1))) return Err(Error::Unsupported());           // More frames.
    rstd_try(skip_name(bits));
    if (rstd_try(bits.read(1)) || rstd_try(bits.read(1)) || rstd_try(bits.read(2)))
        return Err(Error::Unsupported()); // Gaborish or edge-preserving filter.
    rstd_try(skip_extensions(bits));
    rstd_try(skip_extensions(bits));
    return Ok(group_dim);
}
} // namespace

auto read_metadata(Bits& bits) -> JxlResult<Metadata> {
    if (rstd_try(bits.read(16)) != 0x0aff) return Err(Error::InvalidData());
    const auto size = rstd_try(read_size(bits));
    Metadata   metadata {};
    metadata.header.width  = u32(size.width);
    metadata.header.height = u32(size.height);
    if (rstd_try(bits.read(1))) {
        metadata.xyb = true;
    } else {
        rstd_try(read_image_fields(bits, metadata));
    }
    if (! rstd_try(bits.read(1))) {
        if (metadata.xyb && ! rstd_try(bits.read(1))) return Err(Error::Unsupported());
        if (rstd_try(bits.read(3))) return Err(Error::Unsupported());
    }
    rstd_try(bits.align());
    return Ok(metadata);
}

auto read_frame(Bits& bits, const Metadata& metadata, Workspace& work) -> JxlResult<Frame> {
    if (metadata.xyb) return Err(Error::Unsupported());
    const auto dim      = rstd_try(read_group_dim(bits, metadata.header.alpha));
    const auto grid     = rstd_try(GroupGrid::make(metadata.header, dim));
    auto       sections = rstd_try(read_sections(bits, grid.section_count(), work));
    return Ok(Frame { grid, rstd::move(sections) });
}
} // namespace lijxl
