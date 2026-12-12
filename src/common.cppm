module;
#include <rstd/macro.hpp>
module lijxl:common;
import lijxl;

using namespace rstd::prelude;

namespace lijxl
{
using rstd::alloc::SharedAllocator;
using namespace rstd::literals;

constexpr auto container_signature  = "\x00\x00\x00\x0cJXL \x0d\x0a\x87\x0a"_bytes;
constexpr auto codestream_signature = "\xff\x0a"_bytes;

template<typename T>
auto clamped_gradient(T left, T top, T northwest) noexcept -> T {
    const auto gradient = left + top - northwest;
    return rstd::cmp::max(rstd::cmp::min(left, top),
                          rstd::cmp::min(rstd::cmp::max(left, top), gradient));
}

template<typename T>
using Buffer = ::alloc::vec::Vec<T, SharedAllocator>;

class Workspace {
    using Budget = rstd::alloc::BudgetAllocator<SharedAllocator>;
    Budget          budget_;
    SharedAllocator allocator_;

    Workspace(Budget budget, SharedAllocator allocator)
        : budget_(rstd::move(budget)), allocator_(rstd::move(allocator)) {}

public:
    static auto create(usize limit, SharedAllocator upstream) -> JxlResult<Workspace> {
        auto budget = Budget::try_make_in(upstream.clone(), limit, upstream.clone());
        if (budget.is_err()) return Err(Error::Allocation());
        auto allocator = SharedAllocator::try_make_in(rstd::move(upstream), budget->clone());
        if (allocator.is_err()) return Err(Error::Allocation());
        return Ok(Workspace(budget.unwrap(), allocator.unwrap()));
    }

    auto allocator() const -> SharedAllocator { return allocator_.clone(); }

    auto available_bytes() const -> usize {
        const auto stats = budget_.statistics();
        return stats.limit - stats.live_bytes;
    }

    template<typename T>
    auto grow(Buffer<T>& values, usize additional) const -> JxlResult<empty> {
        if (additional <= values.capacity() - values.len()) return Ok(empty {});
        const auto available = available_bytes() / usize(sizeof(T));
        if (additional > available || values.len() > available - additional)
            return Err(Error::LimitExceeded());
        if (values.try_reserve_exact(additional).is_err()) return Err(Error::Allocation());
        return Ok(empty {});
    }

    template<typename T>
    auto reserve(usize count) const -> JxlResult<Buffer<T>> {
        Buffer<T> values(allocator_.clone());
        rstd_try(grow(values, count));
        return Ok(rstd::move(values));
    }

    template<typename T>
    auto make(usize count) const -> JxlResult<Buffer<T>> {
        auto values = rstd_try(reserve<T>(count));
        values.resize_with(count, [] {
            return T {};
        });
        return Ok(rstd::move(values));
    }
};

struct Field {
    unsigned bits, offset;
};

using Fields = array<Field, 4>;
constexpr Fields enum_fields { Field { 0, 0 }, Field { 0, 1 }, Field { 4, 2 }, Field { 6, 18 } };
constexpr Fields chromaticity_fields { Field { 19, 0 },
                                       Field { 19, 524288 },
                                       Field { 20, 1048576 },
                                       Field { 21, 2097152 } };

struct TransferCode {
    TransferFunction function;
    unsigned         code;
};

constexpr array<TransferCode, 6> transfer_codes {
    TransferCode { TransferFunction::Bt709, 1 }, TransferCode { TransferFunction::Linear, 8 },
    TransferCode { TransferFunction::Srgb, 13 }, TransferCode { TransferFunction::Pq, 16 },
    TransferCode { TransferFunction::Dci, 17 },  TransferCode { TransferFunction::Hlg, 18 }
};

constexpr Fields name_fields { Field { 0, 0 }, Field { 4, 0 }, Field { 5, 16 }, Field { 10, 48 } };
constexpr Fields numerator_fields { Field { 0, 100 },
                                    Field { 0, 1000 },
                                    Field { 10, 1 },
                                    Field { 30, 1 } };
constexpr Fields denominator_fields { Field { 0, 1 },
                                      Field { 0, 1001 },
                                      Field { 8, 1 },
                                      Field { 10, 1 } };
constexpr Fields loops_fields { Field { 0, 0 }, Field { 3, 0 }, Field { 16, 0 }, Field { 32, 0 } };
constexpr Fields preview_fields { Field { 6, 1 },
                                  Field { 8, 65 },
                                  Field { 10, 321 },
                                  Field { 12, 1345 } };
constexpr Fields depth_fields { Field { 0, 8 }, Field { 0, 10 }, Field { 0, 12 }, Field { 6, 1 } };
constexpr Fields shift_fields { Field { 0, 0 }, Field { 0, 3 }, Field { 0, 4 }, Field { 3, 1 } };
constexpr Fields cfa_fields { Field { 0, 1 }, Field { 2, 0 }, Field { 4, 3 }, Field { 8, 19 } };
constexpr Fields extra_count_fields { Field { 0, 0 },
                                      Field { 0, 1 },
                                      Field { 4, 2 },
                                      Field { 12, 1 } };
constexpr Fields blend_fields { Field { 0, 0 }, Field { 0, 1 }, Field { 0, 2 }, Field { 2, 3 } };
constexpr Fields blend_alpha_fields { Field { 0, 0 },
                                      Field { 0, 1 },
                                      Field { 0, 2 },
                                      Field { 3, 3 } };
constexpr Fields duration_fields { Field { 0, 0 },
                                   Field { 0, 1 },
                                   Field { 8, 0 },
                                   Field { 32, 0 } };
constexpr Fields layer_size_fields { Field { 8, 0 },
                                     Field { 11, 256 },
                                     Field { 14, 2304 },
                                     Field { 30, 18688 } };
constexpr Fields dimension_fields { Field { 9, 1 },
                                    Field { 13, 1 },
                                    Field { 18, 1 },
                                    Field { 30, 1 } };
constexpr Fields section_fields { Field { 10, 0 },
                                  Field { 14, 1024 },
                                  Field { 22, 17408 },
                                  Field { 30, 4211712 } };

auto unpack_residual(unsigned value) noexcept -> int {
    return static_cast<int>((value >> 1) ^ (0u - (value & 1u)));
}

auto unpack_float(unsigned bits, unsigned width, unsigned exponent_bits) -> float {
    if (width == 32) return f32::from_bits(u32(bits)).to_primitive();
    const unsigned sign          = (bits >> (width - 1)) << 31;
    const unsigned fraction_bits = width - exponent_bits - 1;
    const unsigned mask          = (1u << exponent_bits) - 1;
    unsigned       exponent      = (bits >> fraction_bits) & mask;
    unsigned       fraction      = (bits & ((1u << fraction_bits) - 1)) << (23 - fraction_bits);
    if (exponent == mask) {
        exponent = 255;
    } else if (exponent || (fraction && exponent_bits < 8)) {
        const unsigned bias = mask >> 1;
        if (exponent) {
            exponent += 127 - bias;
        } else {
            // A subnormal with a narrower exponent fits in the normal binary32 range.
            const auto shift = u32(fraction).leading_zeros().to_primitive() - 8;
            fraction         = (fraction << shift) & 0x7fffffu;
            exponent         = 128 - bias - shift;
        }
    }
    return f32::from_bits(u32(sign | (exponent << 23) | fraction)).to_primitive();
}

struct SampleFormat {
    unsigned width, exponent, maximum;
    double   scale;

    SampleFormat(u8 bits, u8 exponent_bits)
        : width(bits.to_primitive()),
          exponent(exponent_bits.to_primitive()),
          maximum(exponent ? 0 : (1u << width) - 1),
          scale(maximum ? 1.0 / maximum : 0.0) {}

    auto decode(int sample) const -> float {
        if (exponent) return unpack_float(static_cast<unsigned>(sample), width, exponent);
        if (width >= 23) return static_cast<float>(sample * scale);
        return static_cast<float>(sample) * static_cast<float>(scale);
    }
};

class Bits {
    slice<u8> bytes_;
    usize     bit_ {};

public:
    explicit Bits(slice<u8> bytes): bytes_(bytes) {}
    auto position() const noexcept -> usize { return bit_; }
    auto remaining() const noexcept -> usize { return bytes_.len() * usize(8) - bit_; }

    auto read(unsigned count) -> JxlResult<unsigned> {
        if (count > 32) return Err(Error::InvalidData());
        if (usize(count) > remaining()) return Err(Error::UnexpectedEof());
        unsigned value  = 0;
        unsigned filled = 0;
        while (filled < count) {
            const unsigned offset = static_cast<unsigned>(bit_.to_primitive() % 8);
            const unsigned take   = rstd::min(8u - offset, count - filled);
            const unsigned byte   = bytes_[bit_ / usize(8)].to_primitive();
            value |= ((byte >> offset) & ((1u << take) - 1)) << filled;
            bit_ += usize(take);
            filled += take;
        }
        return Ok(value);
    }

    auto read_f16() -> JxlResult<float> {
        const auto bits = rstd_try(read(16));
        if ((bits & 0x7c00u) == 0x7c00u) return Err(Error::InvalidData());
        return Ok(unpack_float(bits, 16, 5));
    }

    auto field(Field a, Field b, Field c, Field d) -> JxlResult<unsigned> {
        return field(Fields { a, b, c, d });
    }

    auto field(const Fields& fields) -> JxlResult<unsigned> {
        const auto selected = fields[usize(rstd_try(read(2)))];
        const auto extra    = rstd_try(read(selected.bits));
        if (extra > ~0u - selected.offset) return Err(Error::InvalidData());
        return Ok(selected.offset + extra);
    }

    auto align() -> JxlResult<empty> {
        const unsigned padding = static_cast<unsigned>((8 - bit_.to_primitive() % 8) % 8);
        if (rstd_try(read(padding)) != 0) return Err(Error::InvalidData());
        return Ok(empty {});
    }

    auto skip(usize count) -> JxlResult<empty> {
        if (count > remaining()) return Err(Error::UnexpectedEof());
        bit_ += count;
        return Ok(empty {});
    }

    auto take_bytes(usize count) -> JxlResult<slice<u8>> {
        if (bit_ % usize(8) != usize()) return Err(Error::InvalidData());
        if (count > remaining() / usize(8)) return Err(Error::UnexpectedEof());
        const auto start = bit_ / usize(8);
        bit_ += count * usize(8);
        return Ok(bytes_.subslice(start, count));
    }
};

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

auto read_channel_index(Bits& bits) -> JxlResult<unsigned> {
    return bits.field({ 3, 0 }, { 6, 8 }, { 10, 72 }, { 13, 1096 });
}

struct Opsin {
    array<float, 9> matrix { 11.031566901960783f,  -9.866943921568629f, -0.16462299647058826f,
                             -3.254147380392157f,  4.418770392156863f,  -0.16462299647058826f,
                             -3.6588512862745097f, 2.7129230470588235f, 1.9459282392156863f };
    static constexpr float bias = -0.0037930732552754493f;
    array<float, 3>        biases { bias, bias, bias };
    array<float, 4>        quant_biases { 1.0f - 0.05465007330715401f,
                                          1.0f - 0.07005449891748593f,
                                          1.0f - 0.049935103337343655f,
                                          0.145f };
};

using UpsampleKernel = array<float, 25>;

struct Metadata {
    Header                          header;
    bool                            xyb {};
    Opsin                           opsin;
    slice<ExtraChannelInfo>         extra {};
    array<slice<UpsampleKernel>, 3> upsampling_weights {};
};

struct Passes {
    unsigned            count { 1 };
    array<unsigned, 11> shifts {};
    // Channels at shifts 0, 1 and 2 each belong to one AC pass. Higher shifts use DC.
    array<unsigned, 3> by_shift {};
};

struct GroupGrid {
    unsigned group_dim, groups_x, groups_y, dc_groups;

    Passes passes;

    static auto make(const Header& header, unsigned dim, Passes passes = {})
        -> JxlResult<GroupGrid> {
        const auto x  = (header.coded_width().to_primitive() - 1) / dim + 1;
        const auto y  = (header.coded_height().to_primitive() - 1) / dim + 1;
        const auto dc = rstd::uint64_t((x + 7) / 8) * ((y + 7) / 8);
        if (2 + dc + rstd::uint64_t(x) * y * passes.count > 65536)
            return Err(Error::LimitExceeded());
        return Ok(GroupGrid { dim, x, y, static_cast<unsigned>(dc), passes });
    }

    auto first_group() const noexcept -> unsigned {
        return groups_x * groups_y == 1 && passes.count == 1 ? 0 : 2 + dc_groups;
    }

    auto section_count() const noexcept -> unsigned {
        return first_group() + groups_x * groups_y * passes.count;
    }
};

struct LoopFilter {
    static constexpr float adjacent = static_cast<float>(1.1 * 0.104699568f);
    static constexpr float diagonal = static_cast<float>(1.1 * 0.055680538f);

    bool            gab { true };
    unsigned        epf_iters { 2 };
    array<float, 6> gab_weights { adjacent, diagonal, adjacent, diagonal, adjacent, diagonal };
    array<float, 3> channel_scale { 40.0f, 5.0f, 3.5f };
    float pass0_scale { 0.9f }, pass2_scale { 6.5f }, border_mul { 2.0f / 3.0f }, sigma { 1.0f };

    array<float, 8> sharpness { 0.0f,     1.0f / 7, 2.0f / 7, 3.0f / 7,
                                4.0f / 7, 5.0f / 7, 6.0f / 7, 1.0f };
    float           quant_multiplier { 0.46f };

    auto enabled() const noexcept -> bool { return gab || epf_iters; }
};

auto madd(float a, float b, float c) noexcept -> float {
    return rstd::num::mul_add(f32(a), f32(b), f32(c)).to_primitive();
}

using FilterPixel = array<float, 3>;

struct Chroma {
    unsigned hshift {}, vshift {};
    auto     subsampled() const -> bool { return hshift || vshift; }
    auto     width(unsigned size) const -> unsigned { return ((size - 1) >> hshift) + 1; }
    auto     height(unsigned size) const -> unsigned { return ((size - 1) >> vshift) + 1; }
};

using Blend = BlendInfo;

struct OutputWindow {
    unsigned x {}, y {}, step { 1 };
    bool     raw {};
};

struct Surface {
    unsigned              width {}, height {};
    Buffer<FilterPixel>   colors;
    Buffer<Buffer<float>> extra;
    bool                  before_color {};
};

struct SplinePoint {
    float x {}, y {};
};

struct Spline {
    SplinePoint                start;
    Buffer<SplinePoint>        points;
    array<array<float, 32>, 4> dct {};
};

struct NoiseParams {
    array<float, 8> lut {};
};

struct Plane {
    unsigned    width {}, height {};
    Buffer<int> samples;
    int         hshift {}, vshift {};

    auto same_layout(const Plane& other) const noexcept -> bool {
        return width == other.width && height == other.height && hshift == other.hshift &&
               vshift == other.vshift;
    }
};

struct NativePixels {
    Buffer<Plane>       planes;
    Buffer<FilterPixel> colors;
};

struct FrameTarget {
    Buffer<Spline>                splines;
    float                         base_x {}, base_b { 1 };
    NoiseParams                   noise {};
    unsigned                      visible_index {}, hidden_index {};
    licolor::PixelViewMut         output {};
    array<Buffer<FilterPixel>, 4> pyramid {};
    array<Surface, 4>             references {};
    Buffer<Patch>                 patches;
    Buffer<Blend>                 patch_blends;
    Surface                       rendered {};
    Surface                       pending_reference {};
    bool                          direct {};
    OutputWindow                  window {};
    Option<NativePixels>          capture {};
};

struct Section {
    usize offset, size;
};

struct Sections {
    Buffer<Section>  spans;
    slice<u8>        bytes {};
    usize            total {};
    array<usize, 12> required {};

    auto len() const -> usize { return spans.len(); }
    auto operator[](usize id) const -> slice<u8> {
        const auto span = spans[id];
        return bytes.subslice(span.offset, span.size);
    }
};

auto quant_matrix_multiplier(unsigned v) -> float {
    return f32(0.8f).powf(f32(static_cast<float>(v) - 2.0f)).to_primitive();
}

struct Frame {
    Chroma           chroma {};
    unsigned         upsampling_shift {}, output_width {}, output_height {};
    int              x0 {}, y0 {};
    Blend            blend {};
    Buffer<Blend>    extra_blend;
    Buffer<unsigned> extra_shifts;
    bool             patches {}, splines {}, noise {}, reference_only {}, save_before {};
    unsigned         save_as {};
    FrameInfo        info {};
    Metadata         metadata;
    unsigned         dc_level {};
    bool             use_dc {};
    GroupGrid        grid {};
    bool             modular {}, skip_smoothing {}, ycbcr {};
    float            x_multiplier { 1 }, b_multiplier { 1 };
    LoopFilter       filter;
    Sections         sections;
    bool             skip_progressive {};

    auto color_planes() const -> unsigned {
        return metadata.header.grayscale && ! metadata.xyb && ! ycbcr ? 1u : 3u;
    }
    auto can_reference() const -> bool {
        return ! info.is_last && ! dc_level && (info.duration == u32() || save_as != 0);
    }
    auto displayed() const -> bool { return info.is_last || info.duration != u32(); }
};

struct ParsedMetadata {
    Metadata                         image;
    Option<licolor::icc::Profile>    profile;
    Buffer<ExtraChannelInfo>         extra;
    array<Buffer<UpsampleKernel>, 3> weights {};
};

auto color_error(licolor::icc::Error error) -> Error {
    switch (error) {
    case licolor::icc::Error::Allocation: return Error::Allocation();
    case licolor::icc::Error::LimitExceeded: return Error::LimitExceeded();
    case licolor::icc::Error::Unsupported: return Error::Unsupported();
    case licolor::icc::Error::InvalidData: return Error::InvalidData();
    }
}

auto structured_encoding(const Header& header, licolor::TransferCurve curve)
    -> JxlResult<licolor::ColorEncoding>;
auto read_color_encoding(Bits& bits, Header& header) -> JxlResult<empty>;
auto encode_color_encoding(const GainMapColor& color, usize limit, SharedAllocator allocator)
    -> JxlResult<EncodedImage>;
auto read_metadata(Bits& bits, Workspace& work, usize max_icc_bytes) -> JxlResult<ParsedMetadata>;
auto read_sections(Bits& bits, const GroupGrid& grid, Workspace& work) -> JxlResult<Sections>;
auto read_frame_header(Bits& bits, const Metadata& metadata, Workspace& work, bool preview)
    -> JxlResult<Frame>;
} // namespace lijxl
