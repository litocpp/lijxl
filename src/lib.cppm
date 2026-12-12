module;
#include <rstd/enum.hpp>
export module lijxl;
export import rstd;
export import licolor;

using namespace rstd::prelude;

namespace lijxl
{
struct DecoderState;
using rstd::alloc::SharedAllocator;
} // namespace lijxl

export namespace lijxl
{
class Error {
    RSTD_ENUM(Error,
              (InvalidData),
              (UnexpectedEof),
              (Unsupported),
              (LimitExceeded),
              (Allocation),
              (InvalidState),
              (Io, (rstd::io::Error cause;)))
};

template<typename T>
using JxlResult = Result<T, Error>;

enum class TransferFunction
{
    Srgb,
    Linear,
    Gamma,
    Bt709,
    Icc,
    Pq,
    Hlg,
    Dci
};

struct ToneMapping {
    // Target and minimum luminance in cd/m². linear_below may be relative to display peak.
    f32  intensity_target { 255.0f }, min_nits {};
    bool relative_to_max_display {};
    f32  linear_below {};
};

// A frame lasts duration * ticks_per_second_denominator / ticks_per_second_numerator seconds.
struct Animation {
    u32  ticks_per_second_numerator {}, ticks_per_second_denominator {};
    u32  loops {}; // Zero repeats indefinitely.
    bool have_timecodes {};
};

enum class ExtraChannelType
{
    Alpha,
    Depth,
    SpotColor,
    SelectionMask,
    Black,
    Cfa,
    Thermal,
    Optional = 16
};

struct ExtraChannelInfo {
    ExtraChannelType type { ExtraChannelType::Alpha };
    u8               bits_per_sample { 8 }, dim_shift {};
    // Source association. Integer pixels use straight alpha.
    bool                                   alpha_premultiplied {};
    array<f32, 4>                          spot_color {};
    u32                                    cfa_channel {};
    ::alloc::vec::Vec<u8, SharedAllocator> name;
    u8                                     exponent_bits_per_sample {};

    auto pixel_format() const noexcept -> licolor::PixelFormat;
};

struct FrameInfo {
    u32                                    duration {}, timecode {};
    bool                                   is_last { true };
    ::alloc::vec::Vec<u8, SharedAllocator> name;
};

struct ExtraPlane {
    usize                channel_index {};
    licolor::PixelBuffer pixels;
};

struct DecodedFrame {
    FrameInfo            info;
    licolor::PixelBuffer pixels;
    // CMYK interleaves Black and stores ink coverage. Other formats interleave the first Alpha.
    // Remaining channels are full-size gray planes in codestream order.
    ::alloc::vec::Vec<ExtraPlane, SharedAllocator> extra_planes;
};

// Oriented, interleaved color samples followed by all extra channels in codestream order.
// Values are not clipped or unpremultiplied. Integer samples are scaled by their source maximum.
// Raw CMY and the Black plane retain JPEG XL polarity (1 means no ink).
template<typename T>
    requires(rstd::mtp::same_as<T, f32> || rstd::mtp::same_as<T, u16>)
struct FloatingFrame {
    using Sample = T;
    FrameInfo                             info;
    u32                                   width {}, height {};
    usize                                 channels {};
    ::alloc::vec::Vec<T, SharedAllocator> samples;
};

using FloatFrame = FloatingFrame<f32>;
// Each u16 holds the IEEE 754 binary16 bit pattern of one sample.
using HalfFrame = FloatingFrame<u16>;

struct PreviewInfo {
    u32 width {}, height {};
};

struct ColorDescription {
    // JPEG XL's sRGB primaries also define the linear RGB basis of the inverse Opsin matrix.
    static constexpr licolor::RgbPrimaries srgb_primaries { { f64(.639998686), f64(.330010138) },
                                                            { f64(.300003784), f64(.600003357) },
                                                            { f64(.150002046), f64(.059997204) } };

    TransferFunction         transfer_function { TransferFunction::Srgb };
    u32                      gamma {};
    licolor::Chromaticity    white_point { licolor::Chromaticity::d65() };
    licolor::RgbPrimaries    primaries { srgb_primaries };
    licolor::RenderingIntent rendering_intent { licolor::RenderingIntent::RelativeColorimetric };
};

struct Header {
    // Dimensions match the displayed pixels after applying source_orientation.
    u32              width {}, height {};
    u8               bits_per_sample { 8 };
    bool             grayscale {}, alpha {};
    u8               alpha_bits_per_sample { alpha ? bits_per_sample : u8() };
    u8               source_orientation { 1 };
    TransferFunction transfer_function { TransferFunction::Srgb };
    // For Gamma the encoding exponent is gamma / 10,000,000. Zero otherwise.
    u32                 gamma {};
    Option<Animation>   animation {};
    Option<usize>       alpha_channel {};
    Option<PreviewInfo> preview {};
    // A zero exponent width denotes an integer sample.
    u8 exponent_bits_per_sample {}, alpha_exponent_bits_per_sample {};
    // For embedded profiles use original_icc() instead of the structured coordinates.
    ColorDescription original_color {};
    bool             uses_original_color { true };
    ToneMapping      tone_mapping {};
    // Index of the source Black plane for an embedded CMYK profile.
    Option<usize>            black_channel {};
    bool                     black_is_wide {};
    Option<ColorDescription> output_color {};

    auto is_cmyk() const noexcept -> bool { return uses_original_color && black_channel.is_some(); }
    auto interleaved_extra() const noexcept -> Option<usize> {
        return is_cmyk() ? black_channel : alpha_channel;
    }

    auto pixel_color() const noexcept -> ColorDescription {
        if (output_color.is_some()) return *output_color;
        auto color              = uses_original_color ? original_color : ColorDescription {};
        color.transfer_function = transfer_function;
        color.gamma             = gamma;
        return color;
    }

    auto coded_width() const noexcept -> u32 { return source_orientation > u8(4) ? height : width; }
    auto coded_height() const noexcept -> u32 {
        return source_orientation > u8(4) ? width : height;
    }

    // Integer output uses 16 bits if any interleaved component is floating point or wider than 8 bits.
    auto pixel_format() const noexcept -> licolor::PixelFormat;

    // Use color_encoding() for channel-dependent ICC curves or the HLG display transform.
    auto transfer_curve() const -> Option<licolor::TransferCurve>;
};

struct Image {
    Header               header;
    licolor::PixelBuffer pixels;
    // The embedded profile describes the source even when the output has been converted.
    Option<licolor::icc::Profile>                        profile {};
    FrameInfo                                            frame {};
    ::alloc::vec::Vec<ExtraChannelInfo, SharedAllocator> extra_channels {};
    ::alloc::vec::Vec<ExtraPlane, SharedAllocator>       extra_planes {};
    Option<licolor::icc::Profile>                        output_profile {};

    auto original_icc() const& noexcept [[clang::lifetimebound]]
    -> Option<licolor::icc::ProfileView>;
    auto original_icc() const&& -> Option<licolor::icc::ProfileView> = delete;
    auto pixel_icc() const& noexcept [[clang::lifetimebound]] -> Option<licolor::icc::ProfileView>;
    auto pixel_icc() const&& -> Option<licolor::icc::ProfileView> = delete;
    auto color_encoding(SharedAllocator allocator = {}) const -> JxlResult<licolor::ColorEncoding>;
};

struct DecodeLimits {
    usize max_input_bytes { 256 * 1024 * 1024 };
    // Per displayed frame, including all returned extra planes.
    usize max_output_bytes { 256 * 1024 * 1024 };
    usize max_working_bytes { 256 * 1024 * 1024 };
    usize max_icc_bytes { 16 * 1024 * 1024 };
    usize max_frames { 65536 }; // Includes the preview, hidden reference and DC frames.
};

auto matches_signature(slice<u8> bytes) noexcept -> bool;

class Decoder {
    using Storage = Box<DecoderState, SharedAllocator>;
    Option<Storage> state_;
    explicit Decoder(Storage state) noexcept;
    static auto prepare(slice<u8>                              input,
                        ::alloc::vec::Vec<u8, SharedAllocator> storage,
                        DecodeLimits                           limits,
                        SharedAllocator                        working) -> JxlResult<Decoder>;

public:
    Decoder(const Decoder&)                    = delete;
    auto operator=(const Decoder&) -> Decoder& = delete;
    Decoder(Decoder&&) noexcept;
    auto operator=(Decoder&&) noexcept -> Decoder&;
    ~Decoder();

    // Keep the input alive and unchanged until the decoder is consumed.
    static auto open(slice<u8> input, DecodeLimits limits = {}, SharedAllocator working = {})
        -> JxlResult<Decoder>;

    // Reads through EOF. The retained input is charged against max_input_bytes.
    template<typename Reader>
        requires rstd::Impled<Reader, rstd::io::Read>
    static auto open_reader(Reader reader, DecodeLimits limits = {}, SharedAllocator working = {})
        -> JxlResult<Decoder> {
        ::alloc::vec::Vec<u8, SharedAllocator> storage(working.clone());
        auto read = rstd::io::read_to_end_limited(reader, storage, limits.max_input_bytes);
        if (read.is_err()) {
            auto cause = read.unwrap_err();
            using rstd::io::ErrorKind;
            if (cause.kind() == ErrorKind { ErrorKind::FileTooLarge })
                return Err(Error::LimitExceeded());
            if (cause.kind() == ErrorKind { ErrorKind::OutOfMemory })
                return Err(Error::Allocation());
            return Err(Error::Io(rstd::move(cause)));
        }
        return prepare({}, rstd::move(storage), limits, rstd::move(working));
    }

    auto info() const& noexcept [[clang::lifetimebound]] -> const Header&;
    auto info() const&& -> const Header& = delete;
    auto original_icc() const& noexcept [[clang::lifetimebound]]
    -> Option<licolor::icc::ProfileView>;
    auto original_icc() const&& -> Option<licolor::icc::ProfileView> = delete;
    auto pixel_icc() const& noexcept [[clang::lifetimebound]] -> Option<licolor::icc::ProfileView>;
    auto pixel_icc() const&& -> Option<licolor::icc::ProfileView> = delete;
    // Describes the decoded pixels, including the linear output of XYB with embedded ICC.
    auto color_encoding(SharedAllocator allocator = {}) const -> JxlResult<licolor::ColorEncoding>;
    // Set a gray or RGB destination before reading the preview or any frames.
    auto set_output_color(ColorDescription color, bool grayscale = false) & -> JxlResult<empty>;
    auto set_output_color(licolor::icc::Profile    profile,
                          licolor::RenderingIntent intent =
                              licolor::RenderingIntent::RelativeColorimetric) & -> JxlResult<empty>;
    // Off by default. Rendering preserves the original spot planes.
    auto set_render_spot_colors(bool enabled) & -> JxlResult<empty>;
    // In codestream order.
    auto extra_channels() const& noexcept [[clang::lifetimebound]] -> slice<ExtraChannelInfo>;
    auto extra_channels() const&& -> slice<ExtraChannelInfo> = delete;

    // Returns the oriented preview once. Reading the main image skips an unread preview.
    auto preview(SharedAllocator output = {}) & -> JxlResult<Option<DecodedFrame>>;
    // Returns an owned, oriented canvas. None marks the end of one playthrough.
    // A frame error stops decoding. Metadata stays available until the decoder is consumed.
    auto next_frame(SharedAllocator output = {}) & -> JxlResult<Option<DecodedFrame>>;
    // Advances the same timeline as next_frame and preserves the source alpha association.
    auto next_frame_f32(SharedAllocator output = {}) & -> JxlResult<Option<FloatFrame>>;
    auto next_frame_f16(SharedAllocator output = {}) & -> JxlResult<Option<HalfFrame>>;
    // Consumes the decoder and returns the next displayed frame with the global metadata.
    auto decode(SharedAllocator output = {}) && -> JxlResult<Image>;
};

// Returns the first displayed frame. Use Decoder::next_frame to read the entire animation.
auto decode(slice<u8> input, DecodeLimits limits = {}, SharedAllocator allocator = {})
    -> JxlResult<Image>;

struct EncodeOptions {
    // Force a container even for Level 5. Level 10 always includes a jxll box.
    bool  container = false;
    usize max_output_bytes { 256 * 1024 * 1024 };
};

using EncodedImage = ::alloc::vec::Vec<u8, SharedAllocator>;

// Encodes one lossless Modular image from 8- or 16-bit samples with the sRGB transfer function.
auto encode(licolor::PixelView input, EncodeOptions options = {}, SharedAllocator allocator = {})
    -> JxlResult<EncodedImage>;
} // namespace lijxl

export namespace rstd
{
template<>
struct Impl<fmt::Display, lijxl::Error> : ImplBase<lijxl::Error> {
    auto fmt(fmt::Formatter& f) const -> bool {
        using namespace rstd::literals;
        auto write = [&](ref<str> label) {
            return f.write_fmt(fmt::Arguments::make("JPEG XL error: {}", label));
        };
        RSTD_MATCH(this->self()) {
            RSTD_CASE(InvalidData) {
                return write("invalid data"_str);
            }
            RSTD_CASE(UnexpectedEof) {
                return write("unexpected end of input"_str);
            }
            RSTD_CASE(Unsupported) {
                return write("unsupported feature"_str);
            }
            RSTD_CASE(LimitExceeded) {
                return write("resource limit exceeded"_str);
            }
            RSTD_CASE(Allocation) {
                return write("allocation failed"_str);
            }
            RSTD_CASE(InvalidState) {
                return write("invalid decoder state"_str);
            }
            RSTD_CASE(Io, cause) {
                return write("I/O failed"_str) && f.write_fmt(fmt::Arguments::make(": {}", cause));
            }
        }
        return false;
    }
};

template<>
struct Impl<fmt::Debug, lijxl::Error> : Impl<fmt::Display, lijxl::Error> {};
template<>
struct Impl<error::Error, lijxl::Error> : DefaultInImpl<error::Error, lijxl::Error> {
    auto source() const noexcept -> Option<error::ErrorRef> {
        RSTD_MATCH(this->self()) {
            RSTD_CASE(Io, cause) {
                return Some(dyn<error::Error>::from_ref(cause));
            }
        default: return None();
        }
    }
};
} // namespace rstd
