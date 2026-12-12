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
    const auto layout = licolor::pixel_layout(output.format);
    if (planes.is_empty() || planes.len() != layout.channels) return Err(Error::InvalidData());
    const auto& first  = planes[usize()];
    const auto  width  = header.coded_width().to_primitive();
    const auto  height = header.coded_height().to_primitive();
    if (left > width || first.width > width - left || top > height || first.height > height - top)
        return Err(Error::InvalidData());
    const auto samples = usize(first.width) * usize(first.height);
    if (! filtered.is_empty() && filtered.len() != samples) return Err(Error::InvalidData());
    const auto         colors = header.grayscale ? usize(1) : usize(3);
    array<unsigned, 4> source_max {};
    for (usize c {}; c < planes.len(); ++c) {
        const auto& plane = planes[c];
        if (! plane.same_layout(first) || plane.samples.len() != samples)
            return Err(Error::InvalidData());
        const auto depth = header.alpha && c + usize(1) == planes.len()
                               ? header.alpha_bits_per_sample
                               : header.bits_per_sample;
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
    for (unsigned y = 0; y < first.height; ++y) {
        const auto row = usize(flip_y ? height - 1 - (top + y) : top + y) * y_step;
        for (unsigned x = 0; x < first.width; ++x, ++index) {
            auto dest = row + usize(flip_x ? width - 1 - (left + x) : left + x) * x_step;
            for (usize c {}; c < planes.len(); ++c) {
                unsigned value;
                if (! filtered.is_empty() && c < colors) {
                    const auto sample = f32(filtered[index][c]).max(f32(0)).min(f32(1));
                    value             = (sample * f32(static_cast<float>(target)))
                                            .round_ties_even()
                                            .as_cast<u32>()
                                            .to_primitive();
                } else {
                    const auto max    = source_max[c];
                    const auto sample = planes[c].samples[index];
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
