module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :container;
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

auto write_color_field(auto& bits, const Fields& fields, unsigned value) -> JxlResult<empty> {
    for (usize i {}; i < fields.len(); ++i) {
        const auto field = fields[i];
        if (value < field.offset || value - field.offset >= (1u << field.bits)) continue;
        bits.write(2, static_cast<unsigned>(i.to_primitive()));
        bits.write(field.bits, value - field.offset);
        return Ok(empty {});
    }
    return Err(Error::InvalidData());
}

auto write_color(auto& bits, const ColorDescription& color, bool grayscale) -> JxlResult<empty> {
    using Primaries   = licolor::RgbPrimaries;
    using Point       = licolor::Chromaticity;
    const auto intent = static_cast<unsigned>(color.rendering_intent);
    const bool gamma  = color.transfer_function == TransferFunction::Gamma;
    if (intent > 3 || (! gamma && color.gamma != u32())) return Err(Error::InvalidData());
    const bool defaults = ! grayscale && color.white_point == Point::d65() &&
                          color.primaries == ColorDescription::srgb_primaries &&
                          color.transfer_function == TransferFunction::Srgb && intent == 1;
    bits.write(1, defaults);
    if (defaults) return Ok(empty {});
    const bool embedded = color.transfer_function == TransferFunction::Icc;
    bits.write(1, embedded);
    bits.write(2, grayscale);
    if (embedded) return Ok(empty {});
    const auto point = [&](Point xy) -> JxlResult<empty> {
        for (const auto v : { xy.x, xy.y }) {
            const auto rounded = (v * f64(1000000)).round();
            if (! rounded.is_finite() || rounded < f64(-2097152) || rounded > f64(2097151))
                return Err(Error::InvalidData());
            const auto n = rounded.as_cast<i32>().to_primitive();
            rstd_try(
                write_color_field(bits, chromaticity_fields, unsigned(n < 0 ? -2 * n - 1 : 2 * n)));
        }
        return Ok(empty {});
    };
    const auto white = color.white_point == Point::d65()            ? 1u
                       : color.white_point == Point::equal_energy() ? 10u
                       : color.white_point == Point::dci()          ? 11u
                                                                    : 2u;
    rstd_try(write_color_field(bits, enum_fields, white));
    if (white == 2) rstd_try(point(color.white_point));
    if (! grayscale) {
        const auto& p    = color.primaries;
        const auto  type = p == ColorDescription::srgb_primaries ? 1u
                           : p == Primaries::rec2020()           ? 9u
                           : p == Primaries::p3()                ? 11u
                                                                 : 2u;
        rstd_try(write_color_field(bits, enum_fields, type));
        if (type == 2) {
            rstd_try(point(p.red));
            rstd_try(point(p.green));
            rstd_try(point(p.blue));
        }
    }
    bits.write(1, gamma);
    if (gamma) {
        Header header;
        header.transfer_function = TransferFunction::Gamma;
        header.gamma             = color.gamma;
        if (header.transfer_curve().is_none()) return Err(Error::InvalidData());
        bits.write(24, color.gamma.to_primitive());
    } else {
        unsigned code {};
        for (const auto& entry : transfer_codes)
            if (entry.function == color.transfer_function) code = entry.code;
        if (! code) return Err(Error::InvalidData());
        rstd_try(write_color_field(bits, enum_fields, code));
    }
    return write_color_field(bits, enum_fields, intent);
}

auto write_header(auto& bits, const Header& header, slice<unsigned> sizes) -> JxlResult<empty> {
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
    rstd_try(write_color(bits, header.original_color, header.grayscale));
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
    return Ok(empty {});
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
    for (auto length : licompto::brotli_code_length_order.as_slice().subslice(usize(), usize(8))) {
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

auto encode_color_encoding(const GainMapColor& color, usize limit, SharedAllocator allocator)
    -> JxlResult<EncodedImage> {
    BitCount count;
    rstd_try(write_color(count, color.description(), color.grayscale()));
    count.align();
    const auto bytes = usize(count.bits / 8);
    if (bytes > limit || bytes > usize(255)) return Err(Error::LimitExceeded());
    BitWriter writer { EncodedImage(rstd::move(allocator)) };
    if (writer.bytes.try_reserve_exact(bytes).is_err()) return Err(Error::Allocation());
    rstd_try(write_color(writer, color.description(), color.grayscale()));
    writer.align();
    return Ok(rstd::move(writer.bytes));
}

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
    const auto     prefix_bytes = prefix_size(level10).to_primitive();
    rstd::uint64_t total        = container ? prefix_bytes + 8 : 0;
    for (unsigned i = 0; i < count; ++i) {
        BitCount section;
        raster.write_section(section, i);
        sizes.push(static_cast<unsigned>(section.bits / 8));
        total += section.bits / 8;
        if (total > options.max_output_bytes.to_primitive()) return Err(Error::LimitExceeded());
    }
    BitCount prefix;
    rstd_try(write_header(prefix, header, sizes.as_slice()));
    total += prefix.bits / 8;
    if (total > options.max_output_bytes.to_primitive() ||
        (container && total - prefix_bytes > 0xffffffffu))
        return Err(Error::LimitExceeded());

    BitWriter writer { EncodedImage(rstd::move(allocator)) };
    if (writer.bytes.try_reserve_exact(usize(total)).is_err()) return Err(Error::Allocation());
    if (container) {
        write_container_prefix(writer.bytes, level10);
        write_box_header(writer.bytes, "jxlc"_bytes, usize(total - prefix_bytes - 8));
    }
    rstd_try(write_header(writer, header, sizes.as_slice()));
    for (unsigned i = 0; i < count; ++i) raster.write_section(writer, i);
    return Ok(rstd::move(writer.bytes));
}
} // namespace lijxl
