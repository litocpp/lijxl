module;
#include <rstd/macro.hpp>
module lijxl:render;
import lijxl;
import :common;
import :filter;
import :output;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
auto undo_opsin(mut_ref<FilterPixel[]> pixels, const Metadata& metadata) -> JxlResult<empty> {
    const auto& opsin  = metadata.opsin;
    const auto& header = metadata.header;
    FilterPixel roots;
    for (usize c {}; c < usize(3); ++c) roots[c] = f32(opsin.biases[c]).cbrt().to_primitive();
    const auto curve = header.transfer_curve();
    if (curve.is_none()) return Err(Error::InvalidData());
    for (auto& p : pixels) {
        FilterPixel mixed { p[usize(1)] + p[usize()], p[usize(1)] - p[usize()], p[usize(2)] };
        for (usize c {}; c < usize(3); ++c) {
            const auto v = mixed[c] - roots[c];
            mixed[c]     = madd(v * v, v, opsin.biases[c]);
        }
        for (usize c {}; c < usize(3); ++c) {
            const auto base = c * usize(3);
            float      v    = opsin.matrix[base] * mixed[usize()];
            v               = madd(opsin.matrix[base + usize(1)], mixed[usize(1)], v);
            p[c]            = madd(opsin.matrix[base + usize(2)], mixed[usize(2)], v);
            if (! f32(p[c]).is_finite()) return Err(Error::InvalidData());
        }
        if (header.grayscale) {
            const licolor::LinearSrgb linear { f64(p[usize()]),
                                               f64(p[usize(1)]),
                                               f64(p[usize(2)]) };
            p[usize()] = licolor::relative_luminance(linear).as_cast<f32>().to_primitive();
        }
        const auto channels = header.grayscale ? usize(1) : usize(3);
        for (usize c {}; c < channels; ++c) {
            auto& v = p[c];
            if (header.transfer_function == TransferFunction::Gamma && v <= 1e-5f)
                v = 0;
            else
                v = curve->encode(f64(v)).as_cast<f32>().to_primitive();
        }
    }
    return Ok(empty {});
}

auto render(Buffer<FilterPixel> colors,
            slice<Plane>        alpha,
            const Frame&        frame,
            slice<float>        slopes,
            FrameTarget&        target,
            Workspace&          work) -> JxlResult<empty> {
    const auto& metadata = frame.metadata;
    const auto& header   = metadata.header;
    const auto  width    = header.coded_width().to_primitive(),
                height   = header.coded_height().to_primitive();
    auto        pixels =
        rstd_try(apply_filters(rstd::move(colors), width, height, frame.filter, slopes, work));
    if (frame.dc_level) {
        // A lower-resolution frame supplies DC samples in transform space.
        target.pyramid[usize(frame.dc_level - 1)] = rstd::move(pixels);
        return Ok(empty {});
    }
    if (metadata.xyb) rstd_try(undo_opsin(pixels.deref_mut(), metadata));
    if (frame.ycbcr) {
        for (auto& p : pixels) {
            const auto rgb = licolor::ycbcr601_full_range_to_rgb(
                f32(p[usize(1)] + 128.0f / 255.0f), f32(p[usize()]), f32(p[usize(2)]));
            for (usize c {}; c < usize(3); ++c) p[c] = rgb[c].to_primitive();
        }
    }
    return write_planes(alpha, 0, 0, header, target.output, pixels.as_slice());
}
} // namespace lijxl
