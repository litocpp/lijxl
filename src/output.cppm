module lijxl:output;
import lijxl;
import :common;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
auto write_planes(slice<Plane>           planes,
                  unsigned               left,
                  unsigned               top,
                  const Header&          header,
                  licolor::PixelViewMut  output,
                  slice<array<float, 3>> filtered = {}) -> JxlResult<empty> {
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
    array<unsigned, 4> source_max {};
    for (usize c = integer_start; c < layout.channels; ++c) {
        const auto& plane = planes[c - integer_start];
        if (plane.width != tile_width || plane.height != tile_height ||
            plane.samples.len() != samples || plane.hshift || plane.vshift)
            return Err(Error::InvalidData());
        const auto depth = c == colors ? header.alpha_bits_per_sample : header.bits_per_sample;
        source_max[c]    = (1u << depth.to_primitive()) - 1;
    }
    const auto orientation = header.source_orientation.to_primitive();
    const bool flip_x =
        orientation == 2 || orientation == 3 || orientation == 7 || orientation == 8;
    const bool flip_y =
        orientation == 3 || orientation == 4 || orientation == 6 || orientation == 7;
    const auto pixel_bytes = layout.channels * layout.bytes_per_sample;
    const auto x_step      = orientation > 4 ? output.stride : pixel_bytes;
    const auto y_step      = orientation > 4 ? pixel_bytes : output.stride;
    const bool wide        = layout.bytes_per_sample == usize(2);
    const auto target      = wide ? 65535u : 255u;
    usize      index {};
    for (unsigned y = 0; y < tile_height; ++y) {
        const auto row = usize(flip_y ? height - 1 - (top + y) : top + y) * y_step;
        for (unsigned x = 0; x < tile_width; ++x, ++index) {
            auto dest = row + usize(flip_x ? width - 1 - (left + x) : left + x) * x_step;
            for (usize c {}; c < layout.channels; ++c) {
                unsigned value;
                if (c < integer_start) {
                    const auto sample = f32(filtered[index][c]).max(f32(0)).min(f32(1));
                    value             = (sample * f32(static_cast<float>(target)))
                                            .round_ties_even()
                                            .as_cast<u32>()
                                            .to_primitive();
                } else {
                    const auto max    = source_max[c];
                    const auto sample = planes[c - integer_start].samples[index];
                    value = rstd::cmp::min(static_cast<unsigned>(rstd::cmp::max(sample, 0)), max);
                    if (max != target) value = (value * target + max / 2) / max;
                }
                if (wide) output.bytes[dest++] = u8(value >> 8);
                output.bytes[dest++] = u8(value & 255);
            }
        }
    }
    return Ok(empty {});
}
} // namespace lijxl
