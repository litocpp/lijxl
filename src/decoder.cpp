module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :output;
import :compose;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
namespace
{
auto starts_with(slice<u8> bytes, slice<u8> prefix) noexcept -> bool {
    return bytes.len() >= prefix.len() && bytes.subslice(usize(), prefix.len()) == prefix;
}

auto be32(slice<u8> bytes) -> unsigned {
    return u32::from_be_bytes(
               { bytes[usize(0)], bytes[usize(1)], bytes[usize(2)], bytes[usize(3)] })
        .to_primitive();
}

struct ContainerBox {
    slice<u8> type;
    slice<u8> payload;
};

auto next_box(slice<u8>& bytes) -> JxlResult<ContainerBox> {
    if (bytes.len() < usize(8)) return Err(Error::UnexpectedEof());
    const auto     type = bytes.subslice(usize(4), usize(4));
    rstd::uint64_t size = be32(bytes);
    usize          start(8);
    if (size == 1) {
        if (bytes.len() < usize(16)) return Err(Error::UnexpectedEof());
        size  = (rstd::uint64_t(be32(bytes.subslice(usize(8), usize(4)))) << 32) |
                be32(bytes.subslice(usize(12), usize(4)));
        start = usize(16);
    } else if (size == 0) {
        size = bytes.len().to_primitive();
    }
    if (size < start.to_primitive()) return Err(Error::InvalidData());
    if (size > bytes.len().to_primitive()) return Err(Error::UnexpectedEof());
    const auto length  = usize(static_cast<rstd::size_t>(size));
    const auto payload = bytes.subslice(start, length - start);
    bytes              = bytes.subslice(length, bytes.len() - length);
    return Ok(ContainerBox { type, payload });
}

auto extract_codestream(slice<u8> input, Workspace& work, Buffer<u8>& joined)
    -> JxlResult<slice<u8>> {
    if (starts_with(input, codestream_signature)) return Ok(input);
    if (! starts_with(input, container_signature)) {
        if (starts_with(container_signature, input) || starts_with(codestream_signature, input))
            return Err(Error::UnexpectedEof());
        return Err(Error::InvalidData());
    }
    auto bytes = input.subslice(container_signature.len(), input.len() - container_signature.len());
    const auto file_type = rstd_try(next_box(bytes));
    const auto brands    = file_type.payload;
    if (file_type.type != "ftyp"_bytes || brands.len() < usize(12) ||
        brands.len() % usize(4) != usize() || ! starts_with(brands, "jxl "_bytes))
        return Err(Error::InvalidData());
    const auto version = be32(brands.subslice(usize(4), usize(4)));
    if (version > 1) return Err(Error::Unsupported());
    bool compatible = false;
    for (usize i(8); i < brands.len(); i += usize(4))
        compatible |= brands.subslice(i, usize(4)) == "jxl "_bytes;
    if (! compatible) return Err(Error::InvalidData());

    bool      complete  = false;
    bool      first_box = true;
    unsigned  next_part = 0;
    slice<u8> stream;
    while (! bytes.is_empty()) {
        const auto box = rstd_try(next_box(bytes));
        if (box.type == "ftyp"_bytes || box.type == "JXL "_bytes) return Err(Error::InvalidData());
        if (box.type == "jxll"_bytes) {
            if (! first_box || box.payload.len() != usize(1)) return Err(Error::InvalidData());
            const auto level = box.payload[usize()];
            if (level != u8(5) && level != u8(10)) return Err(Error::Unsupported());
        }
        first_box = false;
        if (box.type == "jxlc"_bytes) {
            if (complete || next_part != 0) return Err(Error::InvalidData());
            stream   = box.payload;
            complete = true;
        } else if (box.type == "jxlp"_bytes) {
            if (complete || box.payload.len() < usize(4)) return Err(Error::InvalidData());
            const auto marker = be32(box.payload);
            const auto index  = marker & 0x7fffffffu;
            if (index != next_part) {
                if (index > next_part && version == 1) return Err(Error::Unsupported());
                return Err(Error::InvalidData());
            }
            ++next_part;
            complete        = (marker >> 31) != 0;
            const auto part = box.payload.subslice(usize(4), box.payload.len() - usize(4));
            if (next_part == 1 && complete) {
                stream = part;
                continue;
            }
            if (next_part == 1) joined = rstd_try(work.reserve<u8>(part.len()));
            if (part.len() > joined.capacity() - joined.len()) {
                const auto desired = rstd::cmp::max(
                    joined.len() + part.len(),
                    rstd::min(input.len(), joined.capacity().saturating_mul(usize(2))));
                rstd_try(work.grow(joined, desired - joined.len()));
            }
            joined.extend_from_slice(part);
        }
    }
    if (! complete) return Err(Error::UnexpectedEof());
    if (next_part > 1) return Ok(joined.as_slice());
    return Ok(stream);
}

auto fits_output(const Header& header, slice<ExtraChannelInfo> extra, usize limit) -> bool {
    const auto interleaved = header.interleaved_extra();
    auto       bytes       = licolor::pixel_bytes(header.pixel_format());
    for (usize i {}; i < extra.len(); ++i) {
        if (interleaved.is_some() && *interleaved == i) continue;
        bytes += licolor::pixel_bytes(extra[i].pixel_format());
    }
    return usize(header.width.to_primitive()) <=
           limit / bytes / usize(header.height.to_primitive());
}

auto profile_view(const Option<licolor::icc::Profile>& profile)
    -> Option<licolor::icc::ProfileView> {
    if (profile.is_none()) return {};
    return Some(profile->view());
}

auto pixel_encoding(const Header&                     header,
                    Option<licolor::icc::ProfileView> profile,
                    SharedAllocator allocator) -> JxlResult<licolor::ColorEncoding> {
    using Encoding = licolor::ColorEncoding;
    if (header.transfer_function == TransferFunction::Icc) {
        if (profile.is_none()) return Err(Error::InvalidData());
        auto result = Encoding::from_icc(*profile, rstd::move(allocator), profile->bytes().len());
        if (result.is_err()) return Err(color_error(result.unwrap_err()));
        return Ok(result.unwrap());
    }
    auto curve = header.transfer_curve();
    if (curve.is_none()) return Err(Error::InvalidData());
    return structured_encoding(header, *curve);
}
} // namespace

auto matches_signature(slice<u8> bytes) noexcept -> bool {
    return starts_with(bytes, codestream_signature) || starts_with(bytes, container_signature);
}

auto ExtraChannelInfo::pixel_format() const noexcept -> licolor::PixelFormat {
    return bits_per_sample > u8(8) || exponent_bits_per_sample != u8()
               ? licolor::PixelFormat::Gray16
               : licolor::PixelFormat::Gray8;
}

auto Header::pixel_format() const noexcept -> licolor::PixelFormat {
    using Format    = licolor::PixelFormat;
    const bool wide = bits_per_sample > u8(8) || exponent_bits_per_sample != u8();
    if (is_cmyk()) return wide || black_is_wide ? Format::Cmyk16 : Format::Cmyk8;
    if (wide || alpha_bits_per_sample > u8(8) || alpha_exponent_bits_per_sample != u8()) {
        if (grayscale) return alpha ? Format::GrayAlpha16 : Format::Gray16;
        return alpha ? Format::Rgba16 : Format::Rgb16;
    }
    if (grayscale) return alpha ? Format::GrayAlpha8 : Format::Gray8;
    return alpha ? Format::Rgba8 : Format::Rgb8;
}

struct DecoderState {
    Workspace                     work;
    Buffer<u8>                    input;
    Buffer<u8>                    joined;
    Bits                          bits;
    ParsedMetadata                metadata;
    usize                         max_output_bytes;
    usize                         remaining_frames;
    usize                         max_icc_bytes;
    Header                        output_header = metadata.image.header;
    Option<licolor::icc::Profile> output_profile {};
    OutputMapping                 mapping {};
    FrameTarget                   target {};
    bool                          preview_pending = metadata.image.header.preview.is_some();
    bool                          started {}, done {}, failed {};

    auto set_color(ColorDescription color, bool grayscale, Option<licolor::icc::Profile> profile)
        -> JxlResult<empty>;
    template<typename T>
    auto next(SharedAllocator output, bool preview = false) -> JxlResult<Option<T>>;
    template<typename T>
    auto advance(SharedAllocator output, bool preview) -> JxlResult<Option<T>>;
    auto create_frame(const Header& header, FrameInfo info, SharedAllocator output) const
        -> JxlResult<DecodedFrame>;
};

Decoder::Decoder(Storage state) noexcept: state_(Some(rstd::move(state))) {
}
Decoder::Decoder(Decoder&& other) noexcept: state_(other.state_.take()) {
}
auto Decoder::operator=(Decoder&& other) noexcept -> Decoder& {
    if (this != &other) state_ = other.state_.take();
    return *this;
}
Decoder::~Decoder() = default;

auto Decoder::prepare(slice<u8>       input,
                      Buffer<u8>      storage,
                      DecodeLimits    limits,
                      SharedAllocator working) -> JxlResult<Decoder> {
    if (! storage.is_empty()) input = storage.as_slice();
    if (input.len() > limits.max_input_bytes || input.len() > usize::MAX / usize(8))
        return Err(Error::LimitExceeded());
    auto       work = rstd_try(Workspace::create(limits.max_working_bytes, working.clone()));
    Buffer<u8> joined;
    Bits       bits(rstd_try(extract_codestream(input, work, joined)));
    auto       metadata = rstd_try(read_metadata(bits, work, limits.max_icc_bytes));
    if (! fits_output(metadata.image.header, metadata.image.extra, limits.max_output_bytes))
        return Err(Error::LimitExceeded());
    auto state = Storage::try_make_in(rstd::move(working),
                                      DecoderState { rstd::move(work),
                                                     rstd::move(storage),
                                                     rstd::move(joined),
                                                     bits,
                                                     rstd::move(metadata),
                                                     limits.max_output_bytes,
                                                     limits.max_frames,
                                                     limits.max_icc_bytes });
    if (state.is_err()) return Err(Error::Allocation());
    return Ok(Decoder(state.unwrap()));
}

auto Decoder::open(slice<u8> input, DecodeLimits limits, SharedAllocator working)
    -> JxlResult<Decoder> {
    return prepare(input, {}, limits, rstd::move(working));
}

auto Decoder::info() const& noexcept -> const Header& {
    static constexpr Header empty_header {};
    return state_.is_some() ? (*state_)->output_header : empty_header;
}

auto Decoder::original_icc() const& noexcept -> Option<licolor::icc::ProfileView> {
    if (state_.is_none()) return {};
    return profile_view((*state_)->metadata.profile);
}

auto Decoder::pixel_icc() const& noexcept -> Option<licolor::icc::ProfileView> {
    if (state_.is_none()) return {};
    return info().uses_original_color ? original_icc() : profile_view((*state_)->output_profile);
}

auto Decoder::color_encoding(SharedAllocator allocator) const -> JxlResult<licolor::ColorEncoding> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return pixel_encoding(info(), pixel_icc(), rstd::move(allocator));
}

auto Image::original_icc() const& noexcept -> Option<licolor::icc::ProfileView> {
    return profile_view(profile);
}

auto Image::pixel_icc() const& noexcept -> Option<licolor::icc::ProfileView> {
    return header.uses_original_color ? original_icc() : profile_view(output_profile);
}

auto Image::color_encoding(SharedAllocator allocator) const -> JxlResult<licolor::ColorEncoding> {
    return pixel_encoding(header, pixel_icc(), rstd::move(allocator));
}

auto DecoderState::set_color(ColorDescription              color,
                             bool                          grayscale,
                             Option<licolor::icc::Profile> profile) -> JxlResult<empty> {
    if (started || failed) return Err(Error::InvalidState());
    if ((color.transfer_function == TransferFunction::Icc) != profile.is_some() ||
        (color.transfer_function != TransferFunction::Gamma && color.gamma != u32()))
        return Err(Error::InvalidData());
    if (profile.is_some() && profile->bytes().len() > max_icc_bytes)
        return Err(Error::LimitExceeded());
    const auto& source         = metadata.image.header;
    auto        header         = source;
    header.output_color        = Some(color);
    header.uses_original_color = false;
    header.grayscale           = grayscale;
    header.transfer_function   = color.transfer_function;
    header.gamma               = color.gamma;
    if (! fits_output(header, metadata.image.extra, max_output_bytes))
        return Err(Error::LimitExceeded());
    auto destination = rstd_try(pixel_encoding(header, profile_view(profile), work.allocator()));
    if (destination.is_cmyk()) return Err(Error::Unsupported());
    auto encoding =
        rstd_try(pixel_encoding(source, profile_view(metadata.profile), work.allocator()));
    auto transform = licolor::ColorTransform::make(
        rstd::move(encoding), rstd::move(destination), color.rendering_intent);
    if (transform.is_err()) return Err(color_error(transform.unwrap_err()));
    mapping.transform = Some(transform.unwrap());
    output_profile    = rstd::move(profile);
    output_header     = header;
    return Ok(empty {});
}

auto Decoder::set_output_color(ColorDescription color, bool grayscale) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->set_color(color, grayscale, {});
}

auto Decoder::set_output_color(licolor::icc::Profile    profile,
                               licolor::RenderingIntent intent) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    const bool grayscale = profile.view().header().color_space == licolor::icc::gray_space;
    return (*state_)->set_color(
        { .transfer_function = TransferFunction::Icc, .rendering_intent = intent },
        grayscale,
        Some(rstd::move(profile)));
}

auto Decoder::set_render_spot_colors(bool enabled) & -> JxlResult<empty> {
    if (state_.is_none() || (*state_)->started || (*state_)->failed)
        return Err(Error::InvalidState());
    (*state_)->mapping.render_spots = enabled;
    return Ok(empty {});
}

auto Decoder::extra_channels() const& noexcept -> slice<ExtraChannelInfo> {
    if (state_.is_none()) return {};
    return (*state_)->metadata.image.extra;
}

auto DecoderState::create_frame(const Header& header, FrameInfo info, SharedAllocator output) const
    -> JxlResult<DecodedFrame> {
    auto allocate = [&](licolor::PixelFormat format) -> JxlResult<licolor::PixelBuffer> {
        auto storage = licolor::PixelBuffer::make(
            header.width, header.height, format, max_output_bytes, output.clone());
        if (storage.is_err()) {
            switch (storage.unwrap_err()) {
            case licolor::PixelError::Allocation: return Err(Error::Allocation());
            case licolor::PixelError::LimitExceeded: return Err(Error::LimitExceeded());
            default: return Err(Error::InvalidData());
            }
        }
        return Ok(storage.unwrap());
    };
    auto               pixels = rstd_try(allocate(header.pixel_format()));
    Buffer<ExtraPlane> planes(output.clone());
    const auto         interleaved = header.interleaved_extra();
    const auto         count       = metadata.extra.len() - usize(unsigned(interleaved.is_some()));
    if (planes.try_reserve_exact(count).is_err()) return Err(Error::Allocation());
    for (usize i {}; i < metadata.extra.len(); ++i) {
        if (interleaved.is_some() && *interleaved == i) continue;
        const auto format = metadata.extra[i].pixel_format();
        planes.push(ExtraPlane { i, rstd_try(allocate(format)) });
    }
    return Ok(DecodedFrame { rstd::move(info), rstd::move(pixels), rstd::move(planes) });
}

namespace
{
auto needs_compositing(const Frame& frame, const Header& canvas) -> bool {
    if (frame.x0 || frame.y0 || frame.output_width != canvas.coded_width().to_primitive() ||
        frame.output_height != canvas.coded_height().to_primitive() || frame.blend.mode)
        return true;
    for (const auto& blend : frame.extra_blend)
        if (blend.mode) return true;
    return false;
}

auto can_write_direct(const Frame& frame) -> bool {
    if (frame.patches || frame.splines || frame.noise || frame.upsampling_shift ||
        frame.can_reference())
        return false;
    if (frame.metadata.extra.is_empty()) return true;
    return frame.metadata.extra.len() == usize(1) && frame.metadata.header.alpha &&
           ! frame.metadata.extra[usize()].alpha_premultiplied &&
           (frame.extra_shifts.is_empty() || ! frame.extra_shifts[usize()]);
}
} // namespace

template<typename T>
auto DecoderState::advance(SharedAllocator output, bool want_preview) -> JxlResult<Option<T>> {
    if (want_preview && ! preview_pending) return Ok(Option<T> {});
    started = true;
    while (! done) {
        if (remaining_frames == usize()) return Err(Error::LimitExceeded());
        --remaining_frames;
        const bool preview = preview_pending;
        auto       image   = metadata.image;
        auto&      canvas  = image.header;
        if (preview) {
            canvas.width    = canvas.preview->width;
            canvas.height   = canvas.preview->height;
            preview_pending = false;
        }
        auto frame = rstd_try(read_frame(bits, image, work, preview));
        if (! preview && frame.info.is_last && bits.remaining() != usize())
            return Err(Error::InvalidData());
        if (frame.use_dc && target.pyramid[usize(frame.dc_level)].is_empty())
            return Err(Error::InvalidData());
        if (frame.dc_level && ! target.pyramid[usize(frame.dc_level - 1)].is_empty())
            return Err(Error::InvalidData());

        // Noise seeds count all encoded frames, including skipped previews and noiseless layers.
        if (! preview && frame.displayed()) {
            ++target.visible_index;
            target.hidden_index = 0;
        } else {
            ++target.hidden_index;
        }
        if (preview && ! want_preview) continue;
        const bool displayed = preview || frame.displayed();
        const bool last      = ! preview && frame.info.is_last;
        const bool blend =
            ! frame.reference_only && ! frame.dc_level && needs_compositing(frame, canvas);
        auto destination   = output_header;
        destination.width  = canvas.width;
        destination.height = canvas.height;
        Option<T> result;
        if constexpr (rstd::mtp::same_as<T, DecodedFrame>) {
            if (preview && ! fits_output(destination, image.extra, max_output_bytes))
                return Err(Error::LimitExceeded());
            target.direct =
                displayed && ! blend && mapping.transform.is_none() && can_write_direct(frame);
            if (target.direct) {
                result = Some(
                    rstd_try(create_frame(canvas, rstd::move(frame.info), rstd::move(output))));
                target.output = result->pixels.view_mut();
            }
        } else {
            if (displayed && ! fits_float_output<T>(destination, image.extra, max_output_bytes))
                return Err(Error::LimitExceeded());
            target.direct = false;
        }
        if (frame.modular)
            rstd_try(decode_modular(frame, target, work));
        else
            rstd_try(decode_vardct(frame, target, work));
        if (frame.dc_level) continue;
        for (auto& level : target.pyramid) level = Buffer<FilterPixel> {};
        done = last;
        if (target.direct) {
            target.output = {};
            return Ok(rstd::move(result));
        }

        auto rendered = rstd::move(target.rendered);
        if (blend && ! rendered.before_color)
            rendered = rstd_try(blend_frame(rstd::move(rendered), canvas, frame, target, work));
        const bool save = ! preview && frame.can_reference();
        if (displayed) {
            if constexpr (rstd::mtp::same_as<T, DecodedFrame>) {
                result = Some(rstd_try(
                    create_frame(destination, rstd::move(frame.info), rstd::move(output))));
                rstd_try(write_canvas(rendered, destination, image.extra, mapping, *result));
            } else {
                result = Some(rstd_try(write_float_canvas<T>(rendered,
                                                             destination,
                                                             image.extra,
                                                             mapping,
                                                             rstd::move(frame.info),
                                                             rstd::move(output))));
            }
        }
        if (save) {
            auto& saved = frame.save_before && displayed ? target.pending_reference : rendered;
            target.references[usize(frame.save_as)] = rstd::move(saved);
        }
        if (displayed) return Ok(rstd::move(result));
    }
    return Ok(Option<T> {});
}

template<typename T>
auto DecoderState::next(SharedAllocator output, bool preview) -> JxlResult<Option<T>> {
    if (failed) return Err(Error::InvalidState());
    auto result = advance<T>(rstd::move(output), preview);
    if (result.is_err()) failed = true;
    if (done || failed) target = FrameTarget {};
    return result;
}

auto Decoder::preview(SharedAllocator output) & -> JxlResult<Option<DecodedFrame>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<DecodedFrame>(rstd::move(output), true);
}

auto Decoder::next_frame(SharedAllocator output) & -> JxlResult<Option<DecodedFrame>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<DecodedFrame>(rstd::move(output));
}

auto Decoder::next_frame_f32(SharedAllocator output) & -> JxlResult<Option<FloatFrame>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<FloatFrame>(rstd::move(output));
}

auto Decoder::next_frame_f16(SharedAllocator output) & -> JxlResult<Option<HalfFrame>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<HalfFrame>(rstd::move(output));
}

auto Decoder::decode(SharedAllocator output) && -> JxlResult<Image> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto state = state_.take().unwrap();
    auto next  = rstd_try(state->next<DecodedFrame>(rstd::move(output)));
    if (next.is_none()) return Err(Error::InvalidState());
    auto frame = next.unwrap();
    return Ok(Image { state->output_header,
                      rstd::move(frame.pixels),
                      rstd::move(state->metadata.profile),
                      rstd::move(frame.info),
                      rstd::move(state->metadata.extra),
                      rstd::move(frame.extra_planes),
                      rstd::move(state->output_profile) });
}

auto decode(slice<u8> input, DecodeLimits limits, SharedAllocator allocator) -> JxlResult<Image> {
    auto decoder = rstd_try(Decoder::open(input, limits, allocator.clone()));
    return rstd::move(decoder).decode(rstd::move(allocator));
}
} // namespace lijxl
