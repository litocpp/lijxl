module;
#include <rstd/macro.hpp>
module lijxl:encode_bits;
import lijxl;
import :common;
import :container;
import licompto;
using namespace rstd::prelude;
namespace lijxl
{
struct BitCount {
    rstd::uint64_t bits {};
    void           write(unsigned count, unsigned) { bits += count; }
    void           align() { bits = (bits + 7) & ~rstd::uint64_t(7); }
};

struct BitWriter {
    EncodedImage   bytes;
    rstd::uint64_t pending {};
    unsigned       used {};

    void write(unsigned count, rstd::uint64_t value) {
        pending |= (value & ((rstd::uint64_t(1) << count) - 1)) << used;
        used += count;
        while (used >= 8) {
            bytes.push(u8(static_cast<unsigned>(pending & 255)));
            used -= 8;
            pending >>= 8;
        }
    }

    void align() {
        if (used) write(8 - used, 0);
    }
};

auto write_field(auto& bits, const Fields& fields, unsigned value) -> JxlResult<empty> {
    for (usize i {}; i < fields.len(); ++i) {
        const auto field = fields[i];
        if (value < field.offset || (field.bits < 32 && value - field.offset >= (1u << field.bits)))
            continue;
        bits.write(2, static_cast<unsigned>(i.to_primitive()));
        bits.write(field.bits, value - field.offset);
        return Ok(empty {});
    }
    return Err(Error::InvalidData());
}

auto packed(int sample) -> unsigned {
    return (unsigned(sample) << 1) ^ (0u - unsigned(sample < 0));
}
auto symbol_width(unsigned value) -> unsigned {
    return 32 - u32(value).leading_zeros().to_primitive();
}

auto encode_bits(auto write, usize limit, SharedAllocator allocator) -> JxlResult<EncodedImage> {
    BitCount count;
    rstd_try(write(count));
    count.align();
    if (count.bits / 8 > limit.to_primitive()) return Err(Error::LimitExceeded());
    BitWriter writer { EncodedImage(rstd::move(allocator)) };
    if (writer.bytes.try_reserve_exact(usize(count.bits / 8)).is_err())
        return Err(Error::Allocation());
    rstd_try(write(writer));
    writer.align();
    return Ok(rstd::move(writer.bytes));
}

void write_alphabet(auto& bits, unsigned size) {
    bits.write(1, size > 1);
    if (size > 1) {
        const auto n = symbol_width(size - 1) - 1;
        bits.write(4, n);
        bits.write(n, size - 1);
    }
}

template<unsigned N>
struct PrefixCodes {
    array<unsigned, N> lengths {}, codes {};
    unsigned           alphabet {}, used {};

    void build(slice<unsigned> counts, unsigned limit = 15) {
        using Tree = licompto::CanonicalHuffman<N, 15>;
        alphabet = used = 0;
        for (usize i {}; i < counts.len(); ++i)
            if (counts[i]) {
                alphabet = static_cast<unsigned>(i.to_primitive()) + 1;
                ++used;
            }
        Tree::build_lengths(counts, lengths.as_mut_slice(), limit).unwrap();
        const auto table = Tree::from_lengths(lengths.as_slice()).unwrap();
        table.visit_codes(limit, [&](unsigned symbol, unsigned length, unsigned code) {
            codes[usize(symbol)] = u32(code).reverse_bits().to_primitive() >> (32 - length);
        });
    }
    void emit(auto& bits, unsigned symbol) const {
        if (used > 1) bits.write(lengths[usize(symbol)], codes[usize(symbol)]);
    }
    void describe(auto& bits) const {
        if (alphabet == 1) return;
        if (used <= 4) {
            bits.write(2, 1);
            bits.write(2, used - 1);
            for (unsigned n = 1; n <= 3; ++n)
                for (unsigned i = 0; i < alphabet; ++i)
                    if (lengths[usize(i)] == n) bits.write(symbol_width(alphabet - 1), i);
            if (used == 4) {
                bool skew = false;
                for (auto n : lengths)
                    if (n == 1) skew = true;
                bits.write(1, skew);
            }
            return;
        }
        bits.write(2, 0);
        array<unsigned, 18> counts {};
        for (unsigned i = 0; i < alphabet; ++i) ++counts[usize(lengths[usize(i)])];
        PrefixCodes<18> meta;
        meta.build(counts.as_slice(), 5);
        constexpr array<unsigned, 6> values { 0u, 7u, 3u, 2u, 1u, 15u };
        constexpr array<unsigned, 6> widths { 2u, 4u, 3u, 2u, 2u, 4u };
        unsigned                     space = 32;
        for (auto i : licompto::brotli_code_length_order) {
            const auto n = meta.lengths[usize(i)];
            bits.write(widths[usize(n)], values[usize(n)]);
            if (n) space -= 32 >> n;
            if (! space) break;
        }
        for (unsigned i = 0; i < alphabet; ++i) meta.emit(bits, lengths[usize(i)]);
    }
};

constexpr unsigned alphabet_capacity = 64;
using Histogram                      = array<unsigned, alphabet_capacity>;
using Prefix                         = PrefixCodes<alphabet_capacity>;

void emit_uint(auto& bits, const Prefix& prefix, unsigned value, unsigned base = 0) {
    const auto width = symbol_width(value);
    const auto index = usize(base + width);
    const auto len   = prefix.used == 1 ? 0u : prefix.lengths[index];
    const auto low   = width ? width - 1 : 0;
    bits.write(len + low, prefix.codes[index] | (rstd::uint64_t(value) << len));
}

void write_single_code(auto& bits, const Prefix& code, bool multiple_contexts = true) {
    bits.write(1, 0); // No LZ77.
    if (multiple_contexts) {
        bits.write(1, 1);
        bits.write(2, 0); // One cluster.
    }
    bits.write(1, 1);
    bits.write(4, 0);
    write_alphabet(bits, code.alphabet);
    code.describe(bits);
}

struct FilePrefix {
    bool      level10 {}, container {};
    slice<u8> boxes {}, metadata {}, first_header {};

    auto size(usize stream, usize limit) const -> JxlResult<usize> {
        if (stream > limit) return Err(Error::LimitExceeded());
        if (! level10 && ! container && boxes.is_empty()) return Ok(stream);
        auto prefix = prefix_size(level10) + box_header_size(stream);
        if (prefix > limit - stream || boxes.len() > limit - stream - prefix)
            return Err(Error::LimitExceeded());
        return Ok(prefix + stream + boxes.len());
    }

    void write(EncodedImage& result, usize stream) const {
        if (level10 || container || ! boxes.is_empty()) {
            write_container_prefix(result, level10);
            result.extend_from_slice(boxes);
            write_box_header(result, "jxlc"_bytes, stream);
        }
        result.extend_from_slice(metadata);
        result.extend_from_slice(first_header);
    }
};

auto frame_writer(rstd::uint64_t  bytes,
                  usize           limit,
                  SharedAllocator allocator,
                  FilePrefix      prefix,
                  usize&          offset) -> JxlResult<BitWriter> {
    if (bytes > limit.to_primitive()) return Err(Error::LimitExceeded());
    BitWriter  writer { EncodedImage(rstd::move(allocator)) };
    const auto head   = prefix.metadata.len() + prefix.first_header.len();
    const auto stream = head + usize(bytes);
    const auto total  = rstd_try(prefix.size(stream, head + limit));
    if (writer.bytes.try_reserve_exact(total).is_err()) return Err(Error::Allocation());
    prefix.write(writer.bytes, stream);
    offset = writer.bytes.len();
    return Ok(rstd::move(writer));
}

struct Samples {
    licolor::PixelView view;
    unsigned           stride, bytes;
    bool               inverted;

    static auto from(licolor::PixelView v) -> Samples {
        const auto l = licolor::pixel_layout(v.format);
        return { v,
                 static_cast<unsigned>(licolor::pixel_bytes(v.format).to_primitive()),
                 static_cast<unsigned>(l.bytes_per_sample.to_primitive()),
                 v.format == licolor::PixelFormat::Cmyk8 ||
                     v.format == licolor::PixelFormat::Cmyk16 };
    }
    auto offset(unsigned x, unsigned y) const -> usize {
        return usize(y) * view.stride + usize(x) * usize(stride);
    }
    auto read(usize at, unsigned c) const -> int {
        const auto p = at + usize(c * bytes);
        int        v = view.bytes[p].to_primitive();
        if (bytes == 2) v = v * 256 + view.bytes[p + usize(1)].to_primitive();
        return inverted ? (bytes == 1 ? 255 : 65535) - v : v;
    }
    auto rgb(usize at, unsigned transform) const -> array<int, 3> {
        const int r = read(at, 0), g = read(at, 1), b = read(at, 2);
        if (transform == 10) return { g, b - g, r - g };
        if (transform == 6) {
            const int co = r - b, mid = b + (co >> 1), cg = g - mid;
            return { mid + (cg >> 1), co, cg };
        }
        return { r, g, b };
    }
};

struct ChannelLayout {
    licolor::PixelFormat format;
    unsigned             shift;
};
struct RasterInput {
    u32                       width, height;
    licolor::PixelView        pixels {};
    slice<licolor::PixelView> extra {};
    slice<ChannelLayout>      channels {};
    slice<Patch>              patches {};
    unsigned                  extras {};
    unsigned                  components {};
    slice<f32>                single {};
    slice<u16>                half {};
};
struct VarDctSettings {
    float              distance {};
    VarDctEffort       effort {};
    Passes             passes {};
    unsigned           x_scale { 2 }, b_scale { 2 };
    bool               target {}, linear {}, gaborish {};
    unsigned           epf_iters {};
    array<unsigned, 8> noise {};

    auto has_noise() const -> bool {
        for (auto value : noise)
            if (value) return true;
        return false;
    }
};
auto encode_vardct(const RasterInput&    input,
                   const VarDctSettings& settings,
                   usize                 limit,
                   Workspace&            work,
                   SharedAllocator       allocator,
                   FilePrefix            prefix,
                   usize&                offset) -> JxlResult<EncodedImage>;

auto encode_modular(const RasterInput& input,
                    LosslessEffort     effort,
                    usize              limit,
                    Workspace&         work,
                    SharedAllocator    allocator,
                    FilePrefix         prefix,
                    usize&             offset) -> JxlResult<EncodedImage>;
} // namespace lijxl
