module;
#include <rstd/enum.hpp>
export module lijxl;
export import rstd;
export import licolor;
export import limediameta;

using namespace rstd::prelude;

namespace lijxl
{
struct DecoderState;
struct EncoderState;
struct ContainerState;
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

    auto milliseconds(u32 ticks) const noexcept -> JxlResult<u32>;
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

struct BlendInfo {
    // JPEG XL blend modes 0..4 are replace, add, blend, multiply-add and multiply.
    unsigned mode {}, source {}, alpha {};
    bool     clamp {};
};

struct LayerInfo {
    // Signed origin and dimensions in the unrotated canvas.
    int                                           x {}, y {};
    u32                                           width {}, height {};
    BlendInfo                                     blend {};
    unsigned                                      save_as {};
    bool                                          save_before_color {};
    ::alloc::vec::Vec<BlendInfo, SharedAllocator> extra_blend;
};

struct FrameInfo {
    u32                                    duration {}, timecode {};
    bool                                   is_last { true };
    ::alloc::vec::Vec<u8, SharedAllocator> name;
    Option<LayerInfo>                      layer {};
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
    // Dimensions follow the selected output window and orientation.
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
    bool                     orientation_applied { true };

    auto is_srgb() const noexcept {
        const auto color = pixel_color();
        return transfer_function == TransferFunction::Srgb &&
               color.white_point == licolor::Chromaticity::d65() &&
               (grayscale || color.primaries == ColorDescription::srgb_primaries);
    }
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

    auto coded_width() const noexcept -> u32 {
        return orientation_applied && source_orientation > u8(4) ? height : width;
    }
    auto coded_height() const noexcept -> u32 {
        return orientation_applied && source_orientation > u8(4) ? width : height;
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

struct PixelRegion {
    u32 x {}, y {}, width {}, height {};
};

enum class ProgressiveDetail
{
    Frames,
    Dc,
    Passes
};

struct OutputOptions {
    // Crop in the selected orientation, then sample from the top left at this interval.
    Option<PixelRegion> region {};
    u32                 downsample { 1 };
    bool                keep_orientation {};
    // Interleaved alpha and black are always retained. Float frames keep all channels.
    bool extra_planes { true };
    // Controls process() only. Previews and separate DC frames use their own dimensions.
    bool              preview_events { true };
    ProgressiveDetail detail { ProgressiveDetail::Passes };
};

enum class EventKind
{
    NeedInput,
    BasicInfo,
    Preview,
    FrameHeader,
    Progression,
    Frame,
    Done
};

struct DecodeEvent {
    EventKind kind;
    // Preview, Progression and Frame own independent output buffers.
    Option<DecodedFrame> frame {};
    usize                frame_index {};
    // Progression with zero completed passes is a DC image. Nonzero dc_level means a separate reduced frame.
    unsigned completed_passes {}, total_passes {}, dc_level {};
};

struct DecodeLimits {
    usize max_input_bytes { 256 * 1024 * 1024 };
    // Per displayed frame, including all returned extra planes.
    usize max_output_bytes { 256 * 1024 * 1024 };
    usize max_working_bytes { 256 * 1024 * 1024 };
    usize max_icc_bytes { 16 * 1024 * 1024 };
    usize max_frames { 65536 }; // Includes the preview, hidden reference and DC frames.
    usize max_boxes { 65536 };
    usize max_decompressed_box_bytes { 16 * 1024 * 1024 };
    usize max_total_decompressed_bytes { 64 * 1024 * 1024 };
    limediameta::Metadata metadata {};
};

auto matches_signature(slice<u8> bytes) noexcept -> bool;

using EncodedImage = ::alloc::vec::Vec<u8, SharedAllocator>;

class GainMapColor {
    friend struct GainMap;
    ColorDescription description_;
    bool             grayscale_;
    slice<u8>        encoded_ {};

public:
    explicit GainMapColor(ColorDescription description = {}, bool grayscale = false) noexcept
        : description_(description), grayscale_(grayscale) {}
    auto description() const noexcept -> ColorDescription { return description_; }
    auto grayscale() const noexcept -> bool { return grayscale_; }
    auto encoded_bytes() const noexcept -> slice<u8> { return encoded_; }
};

// Borrows the uncompressed jhgm payload. Keep its storage alive and unchanged.
// Pass codestream to Decoder::open to read the gain image independently.
struct GainMap {
    u8                   version {};
    slice<u8>            metadata {};
    Option<GainMapColor> color {};
    slice<u8>            compressed_icc {};
    slice<u8>            codestream {};

    static auto parse(slice<u8> payload [[clang::lifetimebound]]) -> JxlResult<GainMap>;
    auto        alternate_icc(DecodeLimits limits = {}, SharedAllocator allocator = {}) const
        -> JxlResult<Option<licolor::icc::Profile>>;
    auto serialize(usize           max_output_bytes = usize(256 * 1024 * 1024),
                   SharedAllocator allocator        = {}) const -> JxlResult<EncodedImage>;
};

struct BoxInfo {
    slice<u8>   type, decoded_type, payload;
    usize       offset {}, header_size {};
    bool        extends_to_end {};
    Option<u32> part_index {};
    bool        last_part {};

    auto size() const noexcept -> usize { return header_size + payload.len(); }
    auto compressed() const noexcept -> bool { return type != decoded_type; }
};

struct BoxEdit {
    enum class Action
    {
        InsertBefore,
        Replace,
        Remove
    };

    // Indices refer to the original physical box order. Use boxes().len() to append.
    Action    action;
    usize     index;
    slice<u8> type {}, payload {};
};

struct ExifBox {
    slice<u8>         prefix;
    limediameta::Exif exif;
};

// The TIFF bytes start at II or MM. Pass the original prefix to preserve an Exif preamble.
auto encode_exif(slice<u8>       tiff,
                 slice<u8>       prefix           = {},
                 usize           max_output_bytes = usize(256 * 1024 * 1024),
                 SharedAllocator allocator        = {}) -> JxlResult<EncodedImage>;

class Container {
    friend class Decoder;
    using Storage = Box<ContainerState, SharedAllocator>;
    Option<Storage> state_;
    Container() noexcept;
    explicit Container(Storage state) noexcept;
    static auto prepare(slice<u8>       input,
                        EncodedImage    storage,
                        DecodeLimits    limits,
                        SharedAllocator working,
                        bool            streaming = false) -> JxlResult<Container>;

public:
    Container(const Container&)                    = delete;
    auto operator=(const Container&) -> Container& = delete;
    Container(Container&&) noexcept;
    auto operator=(Container&&) noexcept -> Container&;
    ~Container();

    // Borrow input until the container and any decoder consuming it are destroyed.
    static auto open(slice<u8>       input [[clang::lifetimebound]],
                     DecodeLimits    limits  = {},
                     SharedAllocator working = {}) -> JxlResult<Container>;
    static auto from_bytes(EncodedImage    bytes,
                           DecodeLimits    limits  = {},
                           SharedAllocator working = {}) -> JxlResult<Container>;

    // Reads through EOF. The retained input is charged against max_input_bytes.
    template<typename Reader>
        requires rstd::Impled<Reader, rstd::io::Read>
    static auto open_reader(Reader reader, DecodeLimits limits = {}, SharedAllocator working = {})
        -> JxlResult<Container> {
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
        return from_bytes(rstd::move(storage), limits, rstd::move(working));
    }

    // Physical order, including signature and file type. Naked codestreams have no boxes.
    auto boxes() const& noexcept [[clang::lifetimebound]] -> slice<BoxInfo>;
    auto boxes() const&& -> slice<BoxInfo> = delete;
    auto codestream() const& noexcept [[clang::lifetimebound]] -> slice<u8>;
    auto codestream() const&& -> slice<u8> = delete;
    auto version() const noexcept -> u32;
    auto level() const noexcept -> u8;

    // Serial access only. Compressed contents are expanded once and cached in the working budget.
    auto contents(usize index) const& [[clang::lifetimebound]] -> JxlResult<slice<u8>>;
    auto contents(usize) const&& -> JxlResult<slice<u8>> = delete;
    auto exif(usize index, limediameta::Limits limits = {}) const& [[clang::lifetimebound]]
    -> JxlResult<ExifBox>;
    auto exif(usize, limediameta::Limits = {}) const&& -> JxlResult<ExifBox> = delete;
    auto gain_map(usize index) const& [[clang::lifetimebound]] -> JxlResult<GainMap>;
    auto gain_map(usize) const&& -> JxlResult<GainMap> = delete;

    // Apply edits in ascending index order. Insertions at the same index precede replacement or removal.
    auto rewrite(slice<BoxEdit>  edits,
                 usize           max_output_bytes = usize(256 * 1024 * 1024),
                 SharedAllocator output           = {}) const -> JxlResult<EncodedImage>;
};

class Decoder {
    using Storage = Box<DecoderState, SharedAllocator>;
    Option<Storage> state_;
    explicit Decoder(Storage state) noexcept;
    static auto make(Container file, OutputOptions options) -> JxlResult<Decoder>;
    static auto pull(Box<dyn<rstd::io::Read>, SharedAllocator> input,
                     DecodeLimits                              limits,
                     SharedAllocator                           working,
                     OutputOptions                             options) -> JxlResult<Decoder>;

public:
    Decoder(const Decoder&)                    = delete;
    auto operator=(const Decoder&) -> Decoder& = delete;
    Decoder(Decoder&&) noexcept;
    auto operator=(Decoder&&) noexcept -> Decoder&;
    ~Decoder();

    // Keep the input alive and unchanged until the decoder is consumed.
    static auto open(slice<u8>       input,
                     DecodeLimits    limits  = {},
                     SharedAllocator working = {},
                     OutputOptions   options = {}) -> JxlResult<Decoder>;
    static auto open(Container file, OutputOptions options = {}) -> JxlResult<Decoder>;

    // feed copies and retains input up to max_input_bytes. Close once, then drain to Done.
    static auto stream(DecodeLimits    limits  = {},
                       SharedAllocator working = {},
                       OutputOptions   options = {}) -> JxlResult<Decoder>;
    auto        feed(slice<u8> bytes) & -> JxlResult<empty>;
    auto        close_input() & -> JxlResult<empty>;
    // Push decoders expose info from BasicInfo onward. A final Frame can precede input validation.
    // Drain to Done to validate the tail and access the complete container.
    auto process(SharedAllocator output = {}) & -> JxlResult<DecodeEvent>;
    // Valid between FrameHeader and the next Frame or rewind.
    auto pending_frame() const& noexcept [[clang::lifetimebound]] -> Option<ref<FrameInfo>>;
    // Valid between FrameHeader and the next Frame or rewind.
    auto pending_frame() const&& -> Option<ref<FrameInfo>> = delete;

    // Pull only enough input to open the image, retaining the reader for subsequent frames.
    template<typename Reader>
        requires rstd::Impled<Reader, rstd::io::Read>
    static auto open_stream(Reader          reader,
                            DecodeLimits    limits  = {},
                            SharedAllocator working = {},
                            OutputOptions   options = {}) -> JxlResult<Decoder> {
        auto input = Box<dyn<rstd::io::Read>, SharedAllocator>::try_make_in(working.clone(),
                                                                            rstd::move(reader));
        if (input.is_err()) return Err(Error::Allocation());
        return pull(input.unwrap(), limits, rstd::move(working), options);
    }

    template<typename Reader>
        requires rstd::Impled<Reader, rstd::io::Read>
    static auto open_reader(Reader          reader,
                            DecodeLimits    limits  = {},
                            SharedAllocator working = {},
                            OutputOptions   options = {}) -> JxlResult<Decoder> {
        auto file = Container::open_reader(rstd::move(reader), limits, rstd::move(working));
        if (file.is_err()) return Err(file.unwrap_err());
        return open(file.unwrap(), options);
    }

    auto container() const& noexcept [[clang::lifetimebound]] -> const Container&;
    auto container() const&& -> const Container& = delete;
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

    // Select before the first frame. Independent Modular tiles outside the window may be skipped.
    auto set_output(OutputOptions options) & -> JxlResult<empty>;
    auto frame_index() const noexcept -> usize;
    auto loop_count() const noexcept -> u32;
    auto skip_frames(usize count) & -> JxlResult<usize>;
    // Restore the initial frame position and reference slots while retaining output settings.
    auto rewind() & -> JxlResult<empty>;
    // Zero-based visible frame. False means the requested frame is past the end.
    auto seek_frame(usize index) & -> JxlResult<bool>;
    // Unblended regular frames, including zero-duration layers, at full size in coded orientation.
    auto next_layer(SharedAllocator output = {}) & -> JxlResult<Option<DecodedFrame>>;
    // Hold a rendered canvas until the next advance. Read any row or block without a pixel copy of the full canvas.
    auto prepare_frame() & -> JxlResult<Option<FrameInfo>>;
    auto read_region(u32 x, u32 y, licolor::PixelViewMut output) const& -> JxlResult<empty>;
    auto read_row(u32 y, mut_ref<u8[]> output) const& -> JxlResult<empty>;

    // Returns the preview once. Reading the main image skips an unread preview.
    auto preview(SharedAllocator output = {}) & -> JxlResult<Option<DecodedFrame>>;
    // Returns an owned canvas in the selected orientation. None marks the end of one playthrough.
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

// Fast uses a shared gradient model. Balanced samples predictors and transforms.
// Best also prices additional models and keeps the smallest measured bitstream.
enum class LosslessEffort
{
    Fast,
    Balanced,
    Best
};

enum class VarDctEffort
{
    Fast,
    Balanced,
    Best
};
enum class ProgressiveMode
{
    None,
    Spectral, // Three AC passes in expanding frequency bands.
    Quantized // Two AC passes with one refinement bit.
};

struct VarDctOptions {
    // Choose at most one. The default distance is 1. Zero distance or quality 100 selects lossless.
    Option<f32> quality {};  // 0..100
    Option<f32> distance {}; // 0..25. Positive values below 0.05 use 0.05.
    // Single still image, including container and metadata. Add all boxes before the frame.
    Option<usize>   target_bytes {};
    VarDctEffort    effort { VarDctEffort::Balanced };
    ProgressiveMode progressive { ProgressiveMode::None };
    bool            gaborish {};
    unsigned        epf_iters {}; // 0..3
    array<f32, 8>   noise {};     // XYB strengths in [0, 1), quantized to steps of 1/1024.
};

auto distance_from_quality(f32 quality) -> JxlResult<f32>;

struct EncodeOptions {
    // Level 10 and metadata boxes force a container.
    bool           container = false;
    usize          max_output_bytes { 256 * 1024 * 1024 };
    LosslessEffort effort { LosslessEffort::Balanced };
    // Encoder scratch and packet index. Compressed frames count toward max_output_bytes.
    usize max_working_bytes { 256 * 1024 * 1024 };
    usize max_frames { 65536 }; // Includes preview and reference-only frames.
    // Integer gray/RGB in sRGB or linear sRGB. Alpha and extra planes remain lossless.
    Option<VarDctOptions> vardct {};
};

enum class FloatFormat
{
    GrayF16,
    RgbF16,
    GrayF32,
    RgbF32
};

class EncoderFormat {
    Option<licolor::PixelFormat> integer_;
    FloatFormat                  floating_ { FloatFormat::RgbF32 };

public:
    EncoderFormat(licolor::PixelFormat format): integer_(Some(format)) {}
    EncoderFormat(FloatFormat format): floating_(format) {}
    auto integer_format() const noexcept -> Option<licolor::PixelFormat> { return integer_; }
    auto layout() const noexcept -> licolor::PixelLayout {
        if (integer_.is_some()) return licolor::pixel_layout(*integer_);
        if (static_cast<unsigned>(floating_) > static_cast<unsigned>(FloatFormat::RgbF32))
            return {};
        const bool gray = floating_ == FloatFormat::GrayF16 || floating_ == FloatFormat::GrayF32;
        const bool half = floating_ == FloatFormat::GrayF16 || floating_ == FloatFormat::RgbF16;
        return { usize(gray ? 1 : 3), usize(half ? 2 : 4) };
    }
};

// Tightly interleaved in FloatingFrame order. Half samples contain IEEE binary16 bits.
template<typename T>
struct FloatingView {
    u32      width, height;
    slice<T> samples;
};

struct EncoderConfig {
    // Canvas and frame coordinates are in coded orientation.
    u32                 width {}, height {};
    EncoderFormat       format { licolor::PixelFormat::Rgb8 };
    u8                  orientation { 1 };
    Option<Animation>   animation {};
    Option<PreviewInfo> preview {};
    ColorDescription    color {};
    // Replaces the structured color description. CMYK requires a CMYK profile.
    Option<licolor::icc::ProfileView> icc {};
    // Integer formats implicitly declare interleaved Alpha or Black before these planes.
    // Floating inputs declare every extra channel here, including Alpha.
    slice<ExtraChannelInfo> extra_channels {};
    bool                    alpha_premultiplied {};
};

// Copy all components from a reference saved before color conversion.
struct Patch {
    unsigned source {}, sx {}, sy {}, width {}, height {}, x {}, y {};
};

struct FrameOptions {
    // Zero duration hides nonfinal layers. Timecodes require an animation timebase.
    u32       duration {}, timecode {};
    slice<u8> name {};
    int       x {}, y {};
    BlendInfo blend {};
    // Empty selects replace for every extra channel, including interleaved Alpha.
    slice<BlendInfo> extra_blend {};
    // Nonzero slots and reference-only frames require a later regular frame.
    unsigned     save_as {};
    bool         save_before_color {};
    bool         reference_only {};
    slice<Patch> patches {};
};

class Encoder {
    using Storage = Box<EncoderState, SharedAllocator>;
    Option<Storage> state_;
    explicit Encoder(Storage state) noexcept;

public:
    Encoder(const Encoder&)                    = delete;
    auto operator=(const Encoder&) -> Encoder& = delete;
    Encoder(Encoder&& other) noexcept;
    auto operator=(Encoder&& other) noexcept -> Encoder&;
    ~Encoder();

    // Configuration, names, planes and metadata are consumed during the call.
    static auto create(const EncoderConfig& config,
                       EncodeOptions        options   = {},
                       SharedAllocator      allocator = {}) -> JxlResult<Encoder>;
    // Metadata is emitted in insertion order before the codestream.
    auto add_box(slice<u8> type, slice<u8> payload) & -> JxlResult<empty>;
    auto add_preview(licolor::PixelView        pixels,
                     slice<licolor::PixelView> extra = {}) & -> JxlResult<empty>;
    // Pass separate gray planes in declaration order, at their native resolution.
    auto add_frame(licolor::PixelView        pixels,
                   FrameOptions              frame = {},
                   slice<licolor::PixelView> extra = {}) & -> JxlResult<empty>;
    // Floating channels have the same precision and dimensions as the color samples.
    auto add_frame_f32(FloatingView<f32> pixels, FrameOptions frame = {}) & -> JxlResult<empty>;
    auto add_frame_f16(FloatingView<u16> pixels, FrameOptions frame = {}) & -> JxlResult<empty>;
    auto add_preview_f32(FloatingView<f32> pixels) & -> JxlResult<empty>;
    auto add_preview_f16(FloatingView<u16> pixels) & -> JxlResult<empty>;
    // Counts all submitted frames except the preview.
    auto frame_count() const noexcept -> usize;
    // The last regular frame is marked final here. Successful completion closes the encoder.
    auto finish() & -> JxlResult<EncodedImage>;
};

// Encodes 8- or 16-bit sRGB samples. The default is lossless Modular.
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
                return write("invalid codec state"_str);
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
