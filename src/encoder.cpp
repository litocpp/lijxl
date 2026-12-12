module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import licompto;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
namespace
{
constexpr unsigned group_dim = 256;

struct BitCount {
    rstd::uint64_t bits {};
    void           write(unsigned count, unsigned) { bits += count; }
    void           align() { bits = (bits + 7) & ~rstd::uint64_t(7); }
};

struct BitWriter {
    EncodedImage bytes;
    unsigned     pending {}, used {};

    void write(unsigned count, unsigned value) {
        // The caller reserves the exact size computed by the same section writers.
        while (count != 0) {
            const auto take = rstd::min(8u - used, count);
            pending |= (value & ((1u << take) - 1)) << used;
            used += take;
            count -= take;
            value >>= take;
            if (used == 8) {
                bytes.push(u8(pending));
                pending = used = 0;
            }
        }
    }

    void align() {
        if (used) write(8 - used, 0);
    }
};

void write_size(auto& bits, unsigned value) {
    usize index {};
    while (value > (1u << dimension_fields[index].bits)) ++index;
    const auto field = dimension_fields[index];
    bits.write(2, static_cast<unsigned>(index.to_primitive()));
    bits.write(field.bits, value - field.offset);
}

void write_depth(auto& bits, bool wide) {
    bits.write(1, 0); // Integer samples.
    bits.write(2, wide ? 3 : 0);
    if (wide) bits.write(6, 15);
}

void write_header(auto& bits, const Header& header, slice<unsigned> sizes) {
    const bool wide = header.bits_per_sample == u8(16);
    bits.write(16, 0x0aff);
    bits.write(1, 0);
    write_size(bits, header.height.to_primitive());
    bits.write(3, 0);
    write_size(bits, header.width.to_primitive());

    bits.write(2, 0); // Custom metadata, no extra fields.
    write_depth(bits, wide);
    bits.write(1, ! wide);
    bits.write(2, header.alpha);
    if (header.alpha) {
        bits.write(1, ! wide);
        if (wide) {
            bits.write(2, 0);
            write_depth(bits, true);
            bits.write(5, 0); // Full resolution, no name, straight alpha.
        }
    }
    bits.write(1, 0); // Original color space.
    bits.write(1, ! header.grayscale);
    if (header.grayscale) {
        bits.write(1, 0);
        bits.write(2, 1); // Gray.
        bits.write(2, 1); // D65.
        bits.write(1, 0);
        bits.write(2, 2);
        bits.write(4, 11); // sRGB transfer.
        bits.write(2, 1);
    }
    bits.write(2, 0);
    bits.write(1, 1);
    bits.align();

    bits.write(3, 0);                    // Regular, non-default frame.
    bits.write(1, 1);                    // Modular.
    bits.write(3, 0);                    // No flags or YCbCr transform.
    bits.write(header.alpha ? 4 : 2, 0); // No upsampling.
    bits.write(2, 1);                    // 256-pixel groups.
    bits.write(3, 0);                    // One pass, original dimensions.
    bits.write(header.alpha ? 4 : 2, 0); // Replace.
    bits.write(1, 1);                    // Last frame.
    bits.write(11, 0);                   // Empty name, no filters, extensions or TOC permutation.
    bits.align();
    for (auto size : sizes) {
        usize selector {};
        while (selector < usize(3) && size >= section_fields[selector + usize(1)].offset)
            ++selector;
        bits.write(2, static_cast<unsigned>(selector.to_primitive()));
        bits.write(section_fields[selector].bits, size - section_fields[selector].offset);
    }
    bits.align();
}

void write_alphabet(auto& bits, unsigned size) {
    const auto width = 31u - u32(size - 1).leading_zeros().to_primitive();
    bits.write(1, 1);
    bits.write(4, width);
    bits.write(width, size - 1);
}

void write_group_header(auto& bits) {
    bits.write(1, 1); // Reuse the global tree.
    bits.write(1, 1); // Default weighted predictor.
    bits.write(2, 0); // No transforms.
}

constexpr array<unsigned, 18> residual_lengths { 1u, 4u, 4u, 4u, 5u, 5u, 5u, 5u, 5u,
                                                 5u, 6u, 6u, 6u, 6u, 6u, 6u, 6u, 6u };

auto residual_codes() -> array<unsigned, 18> {
    const auto table =
        licompto::CanonicalHuffman<18, 6>::from_lengths(residual_lengths.as_slice()).unwrap();
    array<unsigned, 18> codes {};
    table.visit_codes(6, [&](unsigned symbol, unsigned length, unsigned code) {
        codes[usize(symbol)] = u32(code).reverse_bits().to_primitive() >> (32 - length);
    });
    return codes;
}

void write_global(auto& bits) {
    bits.write(1, 1); // Default DC dequantization.
    bits.write(1, 1); // Global MA tree and histograms.
    bits.write(1, 0); // No LZ77.
    bits.write(1, 1);
    bits.write(2, 0); // One cluster for all six tree contexts.
    bits.write(1, 1); // Prefix coding.
    bits.write(4, 0); // Hybrid integers with only the exponent in the token.
    write_alphabet(bits, 4);
    bits.write(2, 1); // Simple tree with symbols 0 and 3.
    bits.write(2, 1);
    bits.write(2, 0);
    bits.write(2, 3);
    bits.write(1, 0); // Leaf.
    bits.write(1, 1);
    bits.write(2, 1); // Gradient predictor (5).
    bits.write(3, 0); // Offset 0 and multiplier 1.

    bits.write(1, 0); // No LZ77.
    bits.write(1, 1); // One leaf, one prefix code.
    bits.write(4, 0);
    write_alphabet(bits, 18);

    // Code lengths 1, 4, 5 and 6 each use two bits in the length alphabet.
    bits.write(2, 0);
    for (auto length : code_length_order.as_slice().subslice(usize(), usize(8))) {
        if (length == 1 || length == 4 || length == 5 || length == 6)
            bits.write(3, 3);
        else
            bits.write(2, 0);
    }
    for (auto length : residual_lengths)
        bits.write(2, length == 1 ? 0 : length == 4 ? 2 : length == 5 ? 1 : 3);
    write_group_header(bits);
}

struct Raster {
    licolor::PixelView  input;
    unsigned            channels;
    unsigned            sample_bytes;
    GroupGrid           grid;
    array<unsigned, 18> codes = residual_codes();

    void write_residual(auto& bits, int residual) const {
        const auto value = unsigned(residual < 0 ? -2 * residual - 1 : 2 * residual);
        const auto token = 32u - u32(value).leading_zeros().to_primitive();
        bits.write(residual_lengths[usize(token)], codes[usize(token)]);
        if (token) bits.write(token - 1, value);
    }

    void write_group(auto& bits, unsigned index) const {
        const auto start_x = (index % grid.groups_x) * group_dim;
        const auto start_y = (index / grid.groups_x) * group_dim;
        const auto width   = rstd::min(group_dim, input.width.to_primitive() - start_x);
        const auto height  = rstd::min(group_dim, input.height.to_primitive() - start_y);
        for (unsigned c = 0; c < channels; ++c) {
            array<int, group_dim> previous {};
            for (unsigned y = 0; y < height; ++y) {
                auto offset    = usize(start_y + y) * input.stride +
                                 usize(start_x * channels + c) * usize(sample_bytes);
                int  left      = previous[usize()];
                int  northwest = left;
                for (unsigned x = 0; x < width; ++x) {
                    const auto top        = y ? previous[usize(x)] : left;
                    const auto prediction = clamped_gradient(left, top, northwest);
                    int        sample     = input.bytes[offset].to_primitive();
                    if (sample_bytes == 2)
                        sample = (sample << 8) | input.bytes[offset + usize(1)].to_primitive();
                    write_residual(bits, sample - prediction);
                    previous[usize(x)] = sample;
                    northwest          = top;
                    left               = sample;
                    offset += usize(channels * sample_bytes);
                }
            }
        }
    }

    void write_section(auto& bits, unsigned id) const {
        const auto first_group = grid.first_group();
        if (id == 0) write_global(bits);
        if (id >= first_group) {
            if (first_group) write_group_header(bits);
            write_group(bits, id - first_group);
        }
        bits.align();
    }
};
} // namespace

auto encode(licolor::PixelView input, EncodeOptions options, SharedAllocator allocator)
    -> JxlResult<EncodedImage> {
    if (input.format == licolor::PixelFormat::Cmyk8 || input.format == licolor::PixelFormat::Cmyk16)
        return Err(Error::Unsupported());
    if (input.validate().is_err()) return Err(Error::InvalidData());
    const auto   layout = licolor::pixel_layout(input.format);
    const Header header { input.width,
                          input.height,
                          u8(layout.bytes_per_sample.to_primitive() * 8),
                          layout.channels <= usize(2),
                          layout.has_alpha };
    const auto   width = input.width.to_primitive(), height = input.height.to_primitive();
    if (width > (1u << 30) || height > (1u << 30)) return Err(Error::LimitExceeded());
    const auto   grid      = rstd_try(GroupGrid::make(header, group_dim));
    const auto   count     = grid.section_count();
    const auto   level10   = header.bits_per_sample == u8(16) || width > (1u << 18) ||
                             height > (1u << 18) || rstd::uint64_t(width) * height > (1u << 28);
    const auto   container = options.container || level10;
    const Raster raster { input,
                          static_cast<unsigned>(layout.channels.to_primitive()),
                          static_cast<unsigned>(layout.bytes_per_sample.to_primitive()),
                          grid };

    Buffer<unsigned> sizes(allocator.clone());
    if (sizes.try_reserve_exact(usize(count)).is_err()) return Err(Error::Allocation());
    const auto     prefix_bytes = level10 ? 41u : 32u;
    rstd::uint64_t total        = container ? prefix_bytes + 8 : 0;
    for (unsigned i = 0; i < count; ++i) {
        BitCount section;
        raster.write_section(section, i);
        sizes.push(static_cast<unsigned>(section.bits / 8));
        total += section.bits / 8;
        if (total > options.max_output_bytes.to_primitive()) return Err(Error::LimitExceeded());
    }
    BitCount prefix;
    write_header(prefix, header, sizes.as_slice());
    total += prefix.bits / 8;
    if (total > options.max_output_bytes.to_primitive() ||
        (container && total - prefix_bytes > 0xffffffffu))
        return Err(Error::LimitExceeded());

    BitWriter writer { EncodedImage(rstd::move(allocator)) };
    if (writer.bytes.try_reserve_exact(usize(total)).is_err()) return Err(Error::Allocation());
    if (container) {
        writer.bytes.extend_from_slice(container_signature);
        writer.bytes.extend_from_slice("\x00\x00\x00\x14"
                                       "ftypjxl \x00\x00\x00\x00jxl "_bytes);
        if (level10) writer.bytes.extend_from_slice("\x00\x00\x00\x09jxll\x0a"_bytes);
        writer.bytes.extend_from_slice(u32(total - prefix_bytes).to_be_bytes().as_slice());
        writer.bytes.extend_from_slice("jxlc"_bytes);
    }
    write_header(writer, header, sizes.as_slice());
    for (unsigned i = 0; i < count; ++i) raster.write_section(writer, i);
    return Ok(rstd::move(writer.bytes));
}
} // namespace lijxl
