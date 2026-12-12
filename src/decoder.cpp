module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :container;
import :input;
import :output;
import :compose;
import :progress;
import :render;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
namespace
{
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

auto Animation::milliseconds(u32 ticks) const noexcept -> JxlResult<u32> {
    const auto rate  = ticks_per_second_numerator.to_primitive();
    const auto scale = ticks_per_second_denominator.to_primitive();
    if (! rate || ! scale) return Err(Error::InvalidData());
    const auto product = rstd::uint64_t(ticks.to_primitive()) * scale;
    if (product / rate > 0xffffffffu / 1000) return Err(Error::LimitExceeded());
    const auto ms = product / rate * 1000 + (product % rate * 1000 + rate / 2) / rate;
    if (ms > 0xffffffffu) return Err(Error::LimitExceeded());
    return Ok(u32(static_cast<unsigned>(ms)));
}

enum class Request
{
    Canvas,
    Preview,
    Event,
    Layer
};

struct DecoderState {
    Container                     file;
    ContainerState&               source;
    Workspace&                    work             = source.work;
    usize                         max_output_bytes = source.limits.max_output_bytes;
    usize                         remaining_frames = source.limits.max_frames;
    usize                         max_icc_bytes    = source.limits.max_icc_bytes;
    ParsedMetadata                metadata {};
    Header                        canvas {}, output_header {};
    Option<licolor::icc::Profile> output_profile {};
    OutputMapping                 mapping {};
    OutputOptions                 options {};
    OutputWindow                  window {};
    CodestreamInput               input { source };
    bool                 ready {}, announced {}, preview_pending {}, started {}, done {}, failed {};
    usize                first_frame {}, index {};
    Option<Frame>        pending {};
    Progress             progress {};
    FrameTarget          target {};
    Option<Surface>      prepared {};
    Option<NativePixels> native {};
    DecodeEvent          event { EventKind::NeedInput };

    auto parse_header() -> JxlResult<bool>;
    auto begin_frame() -> JxlResult<bool>;
    auto configure(Header header, OutputOptions selection) -> JxlResult<empty>;
    auto set_color(ColorDescription color, bool grayscale, Option<licolor::icc::Profile> profile)
        -> JxlResult<empty>;
    auto create_frame(const Header& header, FrameInfo info, SharedAllocator output) const
        -> JxlResult<DecodedFrame>;
    auto dc_snapshot(const Frame& frame, SharedAllocator output) -> JxlResult<DecodedFrame>;
    auto layer_image(const Frame& frame, const Surface& rendered, SharedAllocator output)
        -> JxlResult<DecodedFrame>;
    auto pass_limit(const Frame& frame, bool events, bool blend) const -> unsigned;
    template<typename T>
    auto next(SharedAllocator output, Request request = Request::Canvas) -> JxlResult<Option<T>>;
    template<typename T>
    auto advance(SharedAllocator output, Request request) -> JxlResult<Option<T>>;
};

auto DecoderState::configure(Header header, OutputOptions selection) -> JxlResult<empty> {
    if (selection.downsample == u32()) return Err(Error::InvalidData());
    auto result = header;
    if (selection.keep_orientation) {
        result.width               = header.coded_width();
        result.height              = header.coded_height();
        result.orientation_applied = false;
        if (result.preview.is_some() && header.source_orientation > u8(4))
            rstd::mem::swap(result.preview->width, result.preview->height);
    }
    auto rect = PixelRegion { {}, {}, result.width, result.height };
    if (selection.region.is_some()) rect = *selection.region;
    if (rect.width == u32() || rect.height == u32() || rect.x > result.width ||
        rect.y > result.height || rect.width > result.width - rect.x ||
        rect.height > result.height - rect.y)
        return Err(Error::InvalidData());
    result.width  = (rect.width - u32(1)) / selection.downsample + u32(1);
    result.height = (rect.height - u32(1)) / selection.downsample + u32(1);
    if (! fits_output(result,
                      selection.extra_planes ? metadata.image.extra : slice<ExtraChannelInfo> {},
                      max_output_bytes))
        return Err(Error::LimitExceeded());
    canvas        = header;
    output_header = result;
    options       = selection;
    window        = { rect.x.to_primitive(),
                      rect.y.to_primitive(),
                      selection.downsample.to_primitive(),
                      selection.keep_orientation };
    return Ok(empty {});
}

auto DecoderState::parse_header() -> JxlResult<bool> {
    auto parsed = rstd_try(input.parse<ParsedMetadata>([&](Bits& bits) {
        return read_metadata(bits, work, max_icc_bytes);
    }));
    if (parsed.is_none()) return Ok(false);
    metadata    = parsed.unwrap();
    first_frame = input.offset;
    rstd_try(configure(metadata.image.header, options));
    preview_pending = metadata.image.header.preview.is_some();
    ready           = true;
    return Ok(true);
}

auto DecoderState::begin_frame() -> JxlResult<bool> {
    if (remaining_frames == usize()) return Err(Error::LimitExceeded());
    auto image = metadata.image;
    if (preview_pending) {
        image.header.width  = image.header.preview->width;
        image.header.height = image.header.preview->height;
    }
    pending = rstd_try(input.parse<Frame>([&](Bits& bits) {
        return read_frame_header(bits, image, work, preview_pending);
    }));
    if (pending.is_none()) return Ok(false);
    --remaining_frames;
    const auto& frame = *pending;
    if (frame.use_dc && target.pyramid[usize(frame.dc_level)].is_empty())
        return Err(Error::InvalidData());
    if (frame.dc_level && ! target.pyramid[usize(frame.dc_level - 1)].is_empty())
        return Err(Error::InvalidData());
    // Noise seeds advance once per encoded frame, even across input stalls.
    if (! preview_pending && frame.displayed()) {
        ++target.visible_index;
        target.hidden_index = 0;
    } else
        ++target.hidden_index;
    return Ok(true);
}

Decoder::Decoder(Storage state) noexcept: state_(Some(rstd::move(state))) {
}
Decoder::Decoder(Decoder&& other) noexcept: state_(other.state_.take()) {
}
auto Decoder::operator=(Decoder&& other) noexcept -> Decoder& {
    if (this != &other) state_ = other.state_.take();
    return *this;
}
Decoder::~Decoder() = default;

auto Decoder::make(Container file, OutputOptions options) -> JxlResult<Decoder> {
    if (file.state_.is_none()) return Err(Error::InvalidState());
    auto& source = **file.state_;
    auto  state =
        Storage::try_make_in(source.upstream.clone(), DecoderState { rstd::move(file), source });
    if (state.is_err()) return Err(Error::Allocation());
    (*state)->options = options;
    return Ok(Decoder(state.unwrap()));
}

auto Decoder::open(Container file, OutputOptions options) -> JxlResult<Decoder> {
    auto decoder = rstd_try(make(rstd::move(file), options));
    rstd_try((*decoder.state_)->parse_header());
    return Ok(rstd::move(decoder));
}

auto Decoder::open(slice<u8>       input,
                   DecodeLimits    limits,
                   SharedAllocator working,
                   OutputOptions   options) -> JxlResult<Decoder> {
    return open(rstd_try(Container::open(input, limits, rstd::move(working))), options);
}

auto Decoder::stream(DecodeLimits limits, SharedAllocator working, OutputOptions options)
    -> JxlResult<Decoder> {
    return make(rstd_try(Container::prepare({}, {}, limits, rstd::move(working), true)), options);
}

auto Decoder::pull(Box<dyn<rstd::io::Read>, SharedAllocator> input,
                   DecodeLimits                              limits,
                   SharedAllocator                           working,
                   OutputOptions                             options) -> JxlResult<Decoder> {
    auto  decoder      = rstd_try(stream(limits, rstd::move(working), options));
    auto& state        = **decoder.state_;
    state.input.reader = Some(rstd::move(input));
    rstd_try(state.parse_header());
    return Ok(rstd::move(decoder));
}

auto Decoder::feed(slice<u8> bytes) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto& state = **state_;
    if (state.input.closed || state.failed || state.input.reader.is_some())
        return Err(Error::InvalidState());
    rstd_try(state.source.append(bytes));
    state.input.dirty = true;
    return Ok(empty {});
}

auto Decoder::close_input() & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto& state = **state_;
    if (state.input.closed || state.failed || state.input.reader.is_some())
        return Err(Error::InvalidState());
    state.input.closed = state.input.dirty = true;
    return Ok(empty {});
}

auto Decoder::set_output(OutputOptions options) & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto& state = **state_;
    if (state.started || state.failed || ! state.ready) return Err(Error::InvalidState());
    return state.configure(state.canvas, options);
}

auto Decoder::container() const& noexcept -> const Container& {
    static const Container empty_file;
    return state_.is_some() && (*state_)->input.closed && ! (*state_)->input.dirty ? (*state_)->file
                                                                                   : empty_file;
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
    if (state_.is_none() || ! (*state_)->ready) return Err(Error::InvalidState());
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
    if (! ready || started || failed) return Err(Error::InvalidState());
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
    auto destination = rstd_try(pixel_encoding(header, profile_view(profile), work.allocator()));
    if (destination.is_cmyk()) return Err(Error::Unsupported());
    auto encoding =
        rstd_try(pixel_encoding(source, profile_view(metadata.profile), work.allocator()));
    auto transform = licolor::ColorTransform::make(
        rstd::move(encoding), rstd::move(destination), color.rendering_intent);
    if (transform.is_err()) return Err(color_error(transform.unwrap_err()));
    rstd_try(configure(header, options));
    mapping.transform = Some(transform.unwrap());
    output_profile    = rstd::move(profile);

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
    if (! fits_output(header,
                      options.extra_planes ? metadata.image.extra : slice<ExtraChannelInfo> {},
                      max_output_bytes))
        return Err(Error::LimitExceeded());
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
    if (! options.extra_planes)
        return Ok(DecodedFrame { rstd::move(info), rstd::move(pixels), rstd::move(planes) });
    const auto interleaved = header.interleaved_extra();
    const auto count       = metadata.extra.len() - usize(unsigned(interleaved.is_some()));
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

auto DecoderState::dc_snapshot(const Frame& frame, SharedAllocator output)
    -> JxlResult<DecodedFrame> {
    const auto& data = target.pyramid[usize(frame.dc_level - 1)];
    Surface     reduced { frame.output_width,
                          frame.output_height,
                          rstd_try(work.reserve<FilterPixel>(data.len())) };
    reduced.colors.extend_from_slice(data.as_slice());
    rstd_try(convert_surface(reduced, frame));
    auto       header  = canvas;
    const bool rotated = header.source_orientation > u8(4);
    header.width       = u32(rotated ? reduced.height : reduced.width);
    header.height      = u32(rotated ? reduced.width : reduced.height);
    auto destination   = header;
    if (options.keep_orientation) {
        destination.width  = header.coded_width();
        destination.height = header.coded_height();
    }
    auto image = rstd_try(create_frame(destination, {}, rstd::move(output)));
    rstd_try(
        write_canvas(reduced, header, {}, mapping, { 0, 0, 1, options.keep_orientation }, image));
    return Ok(rstd::move(image));
}

auto DecoderState::layer_image(const Frame& frame, const Surface& rendered, SharedAllocator output)
    -> JxlResult<DecodedFrame> {
    auto raw               = canvas;
    raw.source_orientation = u8(1);
    raw.width              = u32(frame.output_width);
    raw.height             = u32(frame.output_height);
    auto decoded           = rstd_try(create_frame(raw, {}, rstd::move(output)));
    if (rendered.before_color) {
        auto converted = rstd_try(copy_surface(rendered, work));
        rstd_try(convert_surface(converted, frame));
        rstd_try(write_canvas(converted, raw, metadata.image.extra, mapping, {}, decoded));
    } else
        rstd_try(write_canvas(rendered, raw, metadata.image.extra, mapping, {}, decoded));
    return Ok(rstd::move(decoded));
}

auto DecoderState::pass_limit(const Frame& frame, bool events, bool blend) const -> unsigned {
    const auto count = frame.grid.passes.count;
    if (! events || options.detail == ProgressiveDetail::Frames || preview_pending ||
        ! frame.displayed() || blend || frame.skip_progressive || frame.patches || frame.splines ||
        frame.save_before || ! frame.grid.first_group())
        return count;
    if (! frame.modular && ! progress.started) return 0;
    return options.detail == ProgressiveDetail::Dc ? count : progress.completed + 1;
}

template<typename T>
auto DecoderState::advance(SharedAllocator output, Request request) -> JxlResult<Option<T>> {
    const bool     events       = request == Request::Event;
    const bool     layers       = request == Request::Layer;
    const bool     want_preview = request == Request::Preview;
    constexpr bool integer      = rstd::mtp::same_as<T, DecodedFrame>;
    constexpr bool prepare      = rstd::mtp::same_as<T, FrameInfo>;
    constexpr bool skip         = rstd::mtp::same_as<T, empty>;
    event                       = DecodeEvent { EventKind::NeedInput, {}, index };
    rstd_try(input.refresh());
    if (! ready && ! rstd_try(parse_header())) return Ok(Option<T> {});
    if (events && ! announced) {
        announced  = true;
        event.kind = EventKind::BasicInfo;
        return Ok(Option<T> {});
    }
    if (want_preview && ! preview_pending) return Ok(Option<T> {});
    started = announced = true;
    prepared            = None();
    native              = None();
    while (! done) {
        const bool preview = preview_pending;
        const bool fresh   = pending.is_none();
        if (fresh && ! rstd_try(begin_frame())) return Ok(Option<T> {});
        auto&      frame     = *pending;
        const bool displayed = preview || frame.displayed();
        const bool layer     = layers && ! preview && ! frame.dc_level && ! frame.reference_only;
        const bool blend     = ! preview && ! frame.reference_only && ! frame.dc_level &&
                               needs_compositing(frame, metadata.image.header);
        const auto count     = frame.grid.passes.count;
        event.total_passes   = count;
        event.dc_level       = frame.dc_level;
        if (events && fresh && ! preview && displayed) {
            event.kind = EventKind::FrameHeader;
            return Ok(Option<T> {});
        }
        if (frame.sections.len() == usize()) {
            auto table = rstd_try(input.parse<Sections>([&](Bits& bits) {
                return read_sections(bits, frame.grid, work);
            }));
            if (table.is_none()) return Ok(Option<T> {});
            frame.sections = table.unwrap();
            if (frame.sections.total > usize::MAX - input.offset)
                return Err(Error::LimitExceeded());
        }
        const auto passes  = pass_limit(frame, events, blend);
        const bool partial = passes < count;
        const auto end     = input.offset + frame.sections.required[usize(passes)];
        if (! rstd_try(input.ensure(end))) return Ok(Option<T> {});
        if (preview && ! want_preview && (! events || ! options.preview_events)) {
            input.offset    = end;
            pending         = None();
            preview_pending = false;
            continue;
        }
        const bool last = ! preview && frame.info.is_last;
        if (last && ! partial && source.stream.len() != end) return Err(Error::InvalidData());
        frame.sections.bytes = source.stream.subslice(input.offset, end - input.offset);
        auto header          = canvas;
        auto destination     = output_header;
        target.window        = window;
        if (preview) {
            header.width       = canvas.preview->width;
            header.height      = canvas.preview->height;
            destination.width  = output_header.preview->width;
            destination.height = output_header.preview->height;
            target.window      = { 0, 0, 1, options.keep_orientation };
        }
        Option<T> result;
        target.direct = false;
        if constexpr (integer || prepare) {
            target.direct = displayed && ! layers && ! partial && ! blend &&
                            mapping.transform.is_none() && can_write_direct(frame);
            if (target.direct) {
                if constexpr (prepare) {
                    target.capture = Some(NativePixels {});
                } else {
                    result        = Some(rstd_try(
                        create_frame(destination, rstd::move(frame.info), rstd::move(output))));
                    target.output = result->pixels.view_mut();
                }
            }
        } else if constexpr (! prepare && ! skip) {
            if (displayed &&
                ! fits_float_output<T>(destination, metadata.image.extra, max_output_bytes))
                return Err(Error::LimitExceeded());
        }
        if (frame.modular)
            rstd_try(decode_modular(frame, target, work, progress, passes));
        else
            rstd_try(decode_vardct(frame, target, work, progress, passes));
        frame.sections.bytes   = {};
        event.completed_passes = passes;
        if (partial) {
            if constexpr (integer) {
                event.kind   = EventKind::Progression;
                auto surface = rstd::move(target.rendered);
                auto image   = rstd_try(create_frame(destination, {}, rstd::move(output)));
                rstd_try(
                    write_canvas(surface, header, metadata.image.extra, mapping, window, image));
                return Ok(Some(rstd::move(image)));
            }
        }
        input.offset    = end;
        progress        = Progress {};
        preview_pending = false;
        if (frame.dc_level) {
            if constexpr (integer) {
                if (events && options.detail != ProgressiveDetail::Frames &&
                    metadata.image.extra.is_empty()) {
                    auto image             = rstd_try(dc_snapshot(frame, rstd::move(output)));
                    event.kind             = EventKind::Progression;
                    event.completed_passes = 0;
                    pending                = None();
                    return Ok(Some(rstd::move(image)));
                }
            }
            pending = None();
            continue;
        }
        for (auto& level : target.pyramid) level = Buffer<FilterPixel> {};
        done = last;
        if (last && input.reader.is_some()) rstd_try(input.finish());
        const bool save = ! preview && frame.can_reference();
        if (! target.direct) {
            auto rendered = rstd::move(target.rendered);
            if constexpr (integer) {
                if (layer)
                    result = Some(rstd_try(layer_image(frame, rendered, rstd::move(output))));
            }
            if (blend && ! rendered.before_color)
                rendered = rstd_try(
                    blend_frame(rstd::move(rendered), metadata.image.header, frame, target, work));
            if constexpr (integer) {
                if (layer) {
                    frame.info.layer = Some(LayerInfo { frame.x0,
                                                        frame.y0,
                                                        u32(frame.output_width),
                                                        u32(frame.output_height),
                                                        frame.blend,
                                                        frame.save_as,
                                                        frame.save_before,
                                                        rstd::move(frame.extra_blend) });
                    result->info     = rstd::move(frame.info);
                } else if (displayed) {
                    result = Some(rstd_try(
                        create_frame(destination, rstd::move(frame.info), rstd::move(output))));
                    rstd_try(write_canvas(
                        rendered, header, metadata.image.extra, mapping, target.window, *result));
                }
            } else if (displayed) {
                if constexpr (prepare) {
                    result = Some(rstd::move(frame.info));
                    if (save && ! frame.save_before)
                        prepared = Some(rstd_try(copy_surface(rendered, work)));
                    else
                        prepared = Some(rstd::move(rendered));
                } else if constexpr (skip) {
                    result = Some(empty {});
                } else {
                    result = Some(rstd_try(write_float_canvas<T>(rendered,
                                                                 header,
                                                                 metadata.image.extra,
                                                                 mapping,
                                                                 destination,
                                                                 target.window,
                                                                 rstd::move(frame.info),
                                                                 rstd::move(output))));
                }
            }
            if (save) {
                auto& saved = frame.save_before && displayed ? target.pending_reference : rendered;
                target.references[usize(frame.save_as)] = rstd::move(saved);
            }
        } else if constexpr (prepare) {
            native = target.capture.take();
            result = Some(rstd::move(frame.info));
        } else
            target.output = {};
        pending = None();
        if (displayed && ! preview) ++index;
        if (result.is_some()) {
            event.kind = preview ? EventKind::Preview : EventKind::Frame;
            return Ok(rstd::move(result));
        }
    }
    rstd_try(input.finish());
    if (input.closed) event.kind = EventKind::Done;
    return Ok(Option<T> {});
}

template<typename T>
auto DecoderState::next(SharedAllocator output, Request request) -> JxlResult<Option<T>> {
    if (failed || (request != Request::Event && ! input.closed && input.reader.is_none()))
        return Err(Error::InvalidState());
    auto result = advance<T>(rstd::move(output), request);
    if (result.is_err()) {
        failed   = true;
        pending  = None();
        progress = Progress {};
        prepared = None();
        native   = None();
    }
    if (done || failed) target = FrameTarget {};
    return result;
}

auto Decoder::process(SharedAllocator output) & -> JxlResult<DecodeEvent> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto& state  = **state_;
    auto  pixels = rstd_try(state.next<DecodedFrame>(rstd::move(output), Request::Event));
    auto  event  = rstd::move(state.event);
    event.frame  = rstd::move(pixels);
    return Ok(rstd::move(event));
}

auto Decoder::pending_frame() const& noexcept -> Option<ref<FrameInfo>> {
    if (state_.is_none() || (*state_)->preview_pending || (*state_)->pending.is_none() ||
        ! (*state_)->pending->displayed())
        return {};
    return Some(ref<FrameInfo>::from_ref((*state_)->pending->info));
}

auto Decoder::frame_index() const noexcept -> usize {
    return state_.is_some() ? (*state_)->index : usize();
}

auto Decoder::loop_count() const noexcept -> u32 {
    return info().animation.is_some() ? info().animation->loops : u32(1);
}

auto Decoder::skip_frames(usize count) & -> JxlResult<usize> {
    if (state_.is_none() || (*state_)->failed) return Err(Error::InvalidState());
    usize skipped {};
    while (skipped < count) {
        if (rstd_try((*state_)->next<empty>({})).is_none()) break;
        ++skipped;
    }
    return Ok(skipped);
}

auto Decoder::rewind() & -> JxlResult<empty> {
    if (state_.is_none()) return Err(Error::InvalidState());
    auto& s = **state_;
    if (! s.ready || s.failed) return Err(Error::InvalidState());
    s.target   = FrameTarget {};
    s.progress = Progress {};
    s.pending  = None();
    s.prepared = None();
    s.native   = None();
    s.input.rewind(s.first_frame);
    s.index            = usize();
    s.remaining_frames = s.source.limits.max_frames;
    s.preview_pending  = s.metadata.image.header.preview.is_some();
    s.started = s.announced = s.done = false;
    return Ok(empty {});
}

auto Decoder::seek_frame(usize index) & -> JxlResult<bool> {
    if (state_.is_none() || (*state_)->failed || ! (*state_)->ready ||
        (! (*state_)->input.closed && (*state_)->input.reader.is_none()))
        return Err(Error::InvalidState());
    if (index < frame_index()) rstd_try(rewind());
    rstd_try(skip_frames(index - frame_index()));
    return Ok(! (*state_)->done);
}

auto Decoder::next_layer(SharedAllocator output) & -> JxlResult<Option<DecodedFrame>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<DecodedFrame>(rstd::move(output), Request::Layer);
}

auto Decoder::prepare_frame() & -> JxlResult<Option<FrameInfo>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<FrameInfo>({});
}

auto Decoder::read_region(u32 x, u32 y, licolor::PixelViewMut output) const& -> JxlResult<empty> {
    if (state_.is_none() || ((*state_)->prepared.is_none() && (*state_)->native.is_none()))
        return Err(Error::InvalidState());
    const auto& s = **state_;
    const auto& h = s.output_header;
    if (output.validate().is_err() || output.format != h.pixel_format() || x > h.width ||
        y > h.height || output.width > h.width - x || output.height > h.height - y)
        return Err(Error::InvalidData());
    auto selected = s.window;
    selected.x += x.to_primitive() * selected.step;
    selected.y += y.to_primitive() * selected.step;
    if (s.native.is_some())
        return write_planes(s.native->planes.as_slice(),
                            0,
                            0,
                            s.canvas,
                            output,
                            selected,
                            s.native->colors.as_slice());
    return write_pixels(*s.prepared, s.canvas, s.metadata.image.extra, s.mapping, selected, output);
}

auto Decoder::read_row(u32 y, mut_ref<u8[]> output) const& -> JxlResult<empty> {
    return read_region(
        {}, y, { info().width, u32(1), info().pixel_format(), output.len(), output });
}

auto Decoder::preview(SharedAllocator output) & -> JxlResult<Option<DecodedFrame>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->next<DecodedFrame>(rstd::move(output), Request::Preview);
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
