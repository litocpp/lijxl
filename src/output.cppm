module;
#include <rstd/macro.hpp>
module lijxl:output;
import lijxl;
import :common;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
auto quantize(float sample, unsigned target) -> unsigned {
    return (f32(sample).max(f32(0)).min(f32(1)) * f32(static_cast<float>(target)))
        .round_ties_even()
        .as_cast<u32>()
        .to_primitive();
}

struct TileBounds {
    unsigned x_begin, x_end, y_begin, y_end;
    unsigned x0, y0, width, height;
    bool     flip_x, flip_y, transpose;

    auto empty() const noexcept -> bool { return x_begin >= x_end || y_begin >= y_end; }
};

auto tile_bounds(unsigned      left,
                 unsigned      top,
                 unsigned      tile_width,
                 unsigned      tile_height,
                 const Header& header,
                 OutputWindow  window,
                 u32           out_width,
                 u32           out_height) -> TileBounds {
    const auto width       = header.coded_width().to_primitive(),
               height      = header.coded_height().to_primitive();
    const auto orientation = window.raw ? 1 : header.source_orientation.to_primitive();
    const bool flip_x =
        orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8;
    const bool flip_y =
        orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7;
    const bool transpose = orientation > 4;
    const auto x0        = transpose ? window.y : window.x;
    const auto y0        = transpose ? window.x : window.y;
    const auto columns   = (transpose ? out_height : out_width).to_primitive();
    const auto rows      = (transpose ? out_width : out_height).to_primitive();
    auto       first     = [&](unsigned a, unsigned origin) {
        return a <= origin ? 0u : 1u + (a - origin - 1u) / window.step;
    };
    const auto x_min = flip_x ? width - left - tile_width : left;
    const auto y_min = flip_y ? height - top - tile_height : top;
    return { first(x_min, x0),
             rstd::min(columns, first(x_min + tile_width, x0)),
             first(y_min, y0),
             rstd::min(rows, first(y_min + tile_height, y0)),
             x0,
             y0,
             width,
             height,
             flip_x,
             flip_y,
             transpose };
}

void visit_region(unsigned      left,
                  unsigned      top,
                  unsigned      tile_width,
                  unsigned      tile_height,
                  const Header& header,
                  OutputWindow  window,
                  u32           out_width,
                  u32           out_height,
                  usize         stride,
                  usize         step,
                  auto          visit) {
    const auto b =
        tile_bounds(left, top, tile_width, tile_height, header, window, out_width, out_height);
    const auto x_step = b.transpose ? stride : step;
    const auto y_step = b.transpose ? step : stride;
    for (unsigned y = b.y_begin; y < b.y_end; ++y) {
        const auto v   = b.y0 + y * window.step;
        const auto row = usize((b.flip_y ? b.height - 1 - v : v) - top) * usize(tile_width);
        for (unsigned x = b.x_begin; x < b.x_end; ++x) {
            const auto u = b.x0 + x * window.step;
            visit(row + usize((b.flip_x ? b.width - 1 - u : u) - left),
                  usize(y) * y_step + usize(x) * x_step);
        }
    }
}

void write_region(unsigned              left,
                  unsigned              top,
                  unsigned              tile_width,
                  unsigned              tile_height,
                  const Header&         header,
                  licolor::PixelViewMut output,
                  OutputWindow          window,
                  auto                  sample) {
    const auto layout = licolor::pixel_layout(output.format);
    const auto wide   = layout.bytes_per_sample == usize(2);
    const auto target = wide ? 65535u : 255u;
    visit_region(left,
                 top,
                 tile_width,
                 tile_height,
                 header,
                 window,
                 output.width,
                 output.height,
                 output.stride,
                 layout.channels * layout.bytes_per_sample,
                 [&](usize index, usize dest) {
                     for (usize c {}; c < layout.channels; ++c) {
                         const auto value = sample(index, c, target);
                         if (wide) output.bytes[dest++] = u8(value >> 8);
                         output.bytes[dest++] = u8(value & 255);
                     }
                 });
}

auto float_channels(const Header& header, slice<ExtraChannelInfo> extra) -> usize {
    return (header.grayscale ? usize(1) : usize(3)) + extra.len();
}

auto write_planes(slice<Plane>          planes,
                  unsigned              left,
                  unsigned              top,
                  const Header&         header,
                  licolor::PixelViewMut output,
                  OutputWindow          window,
                  slice<FilterPixel>    filtered = {}) -> JxlResult<empty> {
    const auto layout        = licolor::pixel_layout(output.format);
    const auto colors        = header.grayscale ? usize(1) : usize(3);
    const auto integer_start = filtered.is_empty() ? usize() : colors;
    if (planes.len() + integer_start != layout.channels) return Err(Error::InvalidData());
    const auto width       = header.coded_width().to_primitive();
    const auto height      = header.coded_height().to_primitive();
    const auto tile_width  = filtered.is_empty() ? planes[usize()].width : width;
    const auto tile_height = filtered.is_empty() ? planes[usize()].height : height;
    if (left > width || tile_width > width - left || top > height || tile_height > height - top)
        return Err(Error::InvalidData());
    const auto samples = usize(tile_width) * usize(tile_height);
    if (! filtered.is_empty() && filtered.len() != samples) return Err(Error::InvalidData());
    const SampleFormat color(header.bits_per_sample, header.exponent_bits_per_sample);
    const SampleFormat alpha(header.alpha_bits_per_sample, header.alpha_exponent_bits_per_sample);
    for (usize c = integer_start; c < layout.channels; ++c) {
        const auto& plane = planes[c - integer_start];
        if (plane.width != tile_width || plane.height != tile_height ||
            plane.samples.len() != samples || plane.hshift || plane.vshift)
            return Err(Error::InvalidData());
    }
    write_region(left,
                 top,
                 tile_width,
                 tile_height,
                 header,
                 output,
                 window,
                 [&](usize index, usize c, unsigned target) {
                     if (c < integer_start) return quantize(filtered[index][c], target);
                     const auto& format = c == colors ? alpha : color;
                     const auto  sample = planes[c - integer_start].samples[index];
                     if (format.exponent) return quantize(format.decode(sample), target);
                     const auto max = format.maximum;
                     const auto value =
                         rstd::cmp::min(static_cast<unsigned>(rstd::cmp::max(sample, 0)), max);
                     if (max == target) return value;
                     return static_cast<unsigned>((rstd::uint64_t(value) * target + max / 2) / max);
                 });
    return Ok(empty {});
}

auto deliver_planes(Buffer<Plane>       planes,
                    Buffer<FilterPixel> colors,
                    const Header&       header,
                    FrameTarget&        target) -> JxlResult<empty> {
    if (target.capture.is_some()) {
        target.capture->planes = rstd::move(planes);
        target.capture->colors = rstd::move(colors);
        return Ok(empty {});
    }
    return write_planes(
        planes.as_slice(), 0, 0, header, target.output, target.window, colors.as_slice());
}

auto validate_canvas(const Surface& image, const Header& header, slice<ExtraChannelInfo> extra)
    -> JxlResult<empty> {
    if (image.width != header.coded_width().to_primitive() ||
        image.height != header.coded_height().to_primitive() || image.extra.len() != extra.len())
        return Err(Error::InvalidData());
    const auto area = usize(image.width) * usize(image.height);
    if (image.colors.len() != area) return Err(Error::InvalidData());
    for (const auto& plane : image.extra)
        if (plane.len() != area) return Err(Error::InvalidData());
    return Ok(empty {});
}

struct OutputMapping {
    Option<licolor::ColorTransform> transform {};
    bool                            render_spots {};

    auto color_at(const Surface&          image,
                  const Header&           header,
                  slice<ExtraChannelInfo> extra,
                  usize                   index,
                  bool                    integer) const -> array<float, 4> {
        const auto&     base = image.colors[index];
        array<float, 4> pixel { base[usize()], base[usize(1)], base[usize(2)], 0.f };
        if (render_spots) {
            for (usize i {}; i < extra.len(); ++i) {
                if (extra[i].type != ExtraChannelType::SpotColor) continue;
                const auto& spot = extra[i].spot_color;
                const float mix  = spot[usize(3)].to_primitive() * image.extra[i][index];
                for (usize c {}; c < usize(3); ++c)
                    pixel[c] = mix * spot[c].to_primitive() + (1.0f - mix) * pixel[c];
            }
        }
        const bool associated = header.alpha && extra[*header.alpha_channel].alpha_premultiplied;
        float      alpha      = 1.0f;
        if (associated && (integer || transform.is_some())) {
            alpha             = image.extra[*header.alpha_channel][index];
            const float scale = 1.0f / rstd::cmp::max(alpha, 1.0f / (1u << 26));
            for (auto& value : pixel) value *= scale;
        }
        if (header.black_channel.is_some() && (integer || transform.is_some())) {
            pixel[usize(3)] = image.extra[*header.black_channel][index];
            for (auto& value : pixel) value = 1.0f - value;
        }
        if (transform.is_none()) return pixel;
        const auto result = transform->apply_channels({ f64(pixel[usize()]),
                                                        f64(pixel[usize(1)]),
                                                        f64(pixel[usize(2)]),
                                                        f64(pixel[usize(3)]) });
        for (usize c {}; c < transform->destination_channels(); ++c) {
            pixel[c] = result[c].as_cast<f32>().to_primitive();
            if (associated && ! integer) pixel[c] *= alpha;
        }
        return pixel;
    }
};

template<typename T>
auto fits_float_output(const Header& header, slice<ExtraChannelInfo> extra, usize limit) -> bool {
    return usize(header.width.to_primitive()) <= limit / usize(sizeof(typename T::Sample)) /
                                                     float_channels(header, extra) /
                                                     usize(header.height.to_primitive());
}

template<typename T>
auto write_float_canvas(const Surface&          image,
                        const Header&           header,
                        slice<ExtraChannelInfo> extra,
                        const OutputMapping&    mapping,
                        const Header&           destination,
                        OutputWindow            window,
                        FrameInfo               info,
                        SharedAllocator         output) -> JxlResult<T> {
    using Sample = typename T::Sample;
    rstd_try(validate_canvas(image, header, extra));
    const auto     channels = float_channels(header, extra);
    const auto     colors   = channels - image.extra.len();
    const auto     size     = usize(destination.width.to_primitive()) *
                              usize(destination.height.to_primitive()) * channels;
    Buffer<Sample> samples(rstd::move(output));
    if (samples.try_reserve_exact(size).is_err()) return Err(Error::Allocation());
    samples.resize_with(size, [] {
        return Sample();
    });
    const auto convert = [](float value) -> Sample {
        if constexpr (rstd::mtp::same_as<Sample, u16>)
            return licolor::encode_f16(f32(value));
        else
            return f32(value);
    };
    visit_region(0,
                 0,
                 image.width,
                 image.height,
                 header,
                 window,
                 destination.width,
                 destination.height,
                 usize(destination.width.to_primitive()) * channels,
                 channels,
                 [&](usize i, usize dest) {
                     const auto pixel = mapping.color_at(image, header, extra, i, false);
                     for (usize c {}; c < colors; ++c) samples[dest++] = convert(pixel[c]);
                     for (const auto& plane : image.extra) samples[dest++] = convert(plane[i]);
                 });
    return Ok(T {
        rstd::move(info), destination.width, destination.height, channels, rstd::move(samples) });
}

auto write_pixels(const Surface&          image,
                  const Header&           header,
                  slice<ExtraChannelInfo> extra,
                  const OutputMapping&    mapping,
                  OutputWindow            window,
                  licolor::PixelViewMut   output) -> JxlResult<empty> {
    rstd_try(validate_canvas(image, header, extra));
    const auto      colors = header.grayscale ? usize(1) : header.is_cmyk() ? usize(4) : usize(3);
    array<float, 4> pixel {};
    write_region(0,
                 0,
                 image.width,
                 image.height,
                 header,
                 output,
                 window,
                 [&](usize i, usize c, unsigned target) {
                     if (c == colors)
                         return quantize(image.extra[*header.alpha_channel][i], target);
                     if (c == usize()) pixel = mapping.color_at(image, header, extra, i, true);
                     return quantize(pixel[c], target);
                 });
    return Ok(empty {});
}

auto write_canvas(const Surface&          image,
                  const Header&           header,
                  slice<ExtraChannelInfo> extra,
                  const OutputMapping&    mapping,
                  OutputWindow            window,
                  DecodedFrame&           output) -> JxlResult<empty> {
    rstd_try(write_pixels(image, header, extra, mapping, window, output.pixels.view_mut()));
    for (auto& plane : output.extra_planes) {
        const auto& source = image.extra[plane.channel_index];
        write_region(0,
                     0,
                     image.width,
                     image.height,
                     header,
                     plane.pixels.view_mut(),
                     window,
                     [&](usize i, usize, unsigned target) {
                         return quantize(source[i], target);
                     });
    }
    return Ok(empty {});
}
} // namespace lijxl
