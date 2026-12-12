module;
#include <rstd/macro.hpp>
module lijxl:render;
import lijxl;
import :common;
import :filter;
import :compose;
import :channels;
import :splines;
import :noise;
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
    Option<licolor::ColorTransform> hlg;
    if (header.transfer_function == TransferFunction::Hlg) {
        auto transform = licolor::ColorTransform::make(
            rstd_try(structured_encoding(header, licolor::TransferCurve::linear())),
            rstd_try(structured_encoding(header, *curve)));
        if (transform.is_err()) return Err(color_error(transform.unwrap_err()));
        hlg = Some(transform.unwrap());
    }
    const bool power    = header.transfer_function == TransferFunction::Gamma ||
                          header.transfer_function == TransferFunction::Dci;
    const auto channels = header.grayscale ? usize(1) : usize(3);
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
        if (hlg.is_some()) {
            const auto encoded =
                hlg->apply({ f64(p[usize()]), f64(p[usize(1)]), f64(p[usize(2)]) });
            for (usize c {}; c < channels; ++c) p[c] = encoded[c].as_cast<f32>().to_primitive();
            continue;
        }
        for (usize c {}; c < channels; ++c) {
            auto& v = p[c];
            if (power && v <= 1e-5f)
                v = 0;
            else
                v = curve->encode(f64(v)).as_cast<f32>().to_primitive();
        }
    }
    return Ok(empty {});
}

auto read_features(Bits& bits, const Frame& frame, FrameTarget& target, Workspace& work)
    -> JxlResult<empty> {
    target.base_x = 0;
    target.base_b = 1;
    if (frame.patches) rstd_try(read_patches(bits, frame, target, work));
    if (frame.splines) rstd_try(read_splines(bits, frame, target, work));
    if (frame.noise) target.noise = rstd_try(read_noise(bits));
    return Ok(empty {});
}

auto expand_surface(Surface& image, const Frame& frame, Workspace& work) -> JxlResult<empty> {
    const auto shift = frame.upsampling_shift;
    const auto w = frame.output_width, h = frame.output_height;
    if (! shift) return Ok(empty {});
    if (usize(w) > usize::MAX / usize(h)) return Err(Error::LimitExceeded());
    auto colors = rstd_try(work.make<FilterPixel>(usize(w) * usize(h)));
    for (usize c {}; c < usize(3); ++c)
        rstd_try(upsample(
            frame,
            shift,
            w,
            h,
            [&](usize i) {
                return image.colors[i][c];
            },
            [&](usize i, float value) {
                colors[i][c] = value;
            }));
    image.colors = rstd::move(colors);
    if (! separate_upsampling(frame)) {
        for (auto& plane : image.extra) {
            auto output = rstd_try(work.make<float>(usize(w) * usize(h)));
            rstd_try(upsample(
                frame,
                shift,
                w,
                h,
                [&](usize i) {
                    return plane[i];
                },
                [&](usize i, float value) {
                    output[i] = value;
                }));
            plane = rstd::move(output);
        }
    }
    image.width  = w;
    image.height = h;
    return Ok(empty {});
}

auto copy_surface(const Surface& image, Workspace& work) -> JxlResult<Surface> {
    Surface copy { image.width, image.height };
    copy.colors = rstd_try(work.reserve<FilterPixel>(image.colors.len()));
    copy.colors.extend_from_slice(image.colors.as_slice());
    copy.extra = rstd_try(work.reserve<Buffer<float>>(image.extra.len()));
    for (const auto& plane : image.extra) {
        auto samples = rstd_try(work.reserve<float>(plane.len()));
        samples.extend_from_slice(plane.as_slice());
        copy.extra.push(rstd::move(samples));
    }
    return Ok(rstd::move(copy));
}

void upsample_chroma(Buffer<FilterPixel>& colors, const Frame& frame) {
    if (! frame.chroma.subsampled()) return;
    const auto width    = frame.metadata.header.coded_width().to_primitive();
    const auto height   = frame.metadata.header.coded_height().to_primitive();
    auto       neighbor = [](unsigned pixel, unsigned length) {
        const auto src = pixel / 2;
        if (pixel & 1) return rstd::min(src + 1, (length - 1) / 2);
        return src ? src - 1 : 0u;
    };
    auto interpolate = [&](usize dest, usize src, usize other) {
        for (auto c : { usize(), usize(2) }) {
            colors[dest][c] = madd(0.25f, colors[other][c], 0.75f * colors[src][c]);
        }
    };
    // Chroma is packed into the top left. Expand backwards to preserve unread samples.
    if (frame.chroma.hshift) {
        const auto rows = frame.chroma.height(height);
        for (unsigned y = 0; y < rows; ++y) {
            const auto row = usize(y) * usize(width);
            for (unsigned x = width; x-- > 0;)
                interpolate(row + usize(x), row + usize(x / 2), row + usize(neighbor(x, width)));
        }
    }
    if (frame.chroma.vshift) {
        for (unsigned y = height; y-- > 0;) {
            auto dest  = usize(y) * usize(width);
            auto src   = usize(y / 2) * usize(width);
            auto other = usize(neighbor(y, height)) * usize(width);
            for (unsigned x = 0; x < width; ++x) interpolate(dest++, src++, other++);
        }
    }
}

auto convert_surface(Surface& image, const Frame& frame) -> JxlResult<empty> {
    const auto& metadata = frame.metadata;
    if (metadata.xyb) rstd_try(undo_opsin(image.colors.deref_mut(), metadata));
    if (frame.ycbcr) {
        for (auto& p : image.colors) {
            const auto rgb = licolor::ycbcr601_full_range_to_rgb(
                f32(p[usize(1)] + 128.0f / 255.0f), f32(p[usize()]), f32(p[usize(2)]));
            for (usize c {}; c < usize(3); ++c) p[c] = rgb[c].to_primitive();
        }
    }
    return Ok(empty {});
}

auto render(Buffer<FilterPixel> colors,
            Buffer<Plane>       extra,
            const Frame&        frame,
            slice<float>        slopes,
            FrameTarget&        target,
            Workspace&          work) -> JxlResult<empty> {
    const auto& metadata = frame.metadata;
    const auto& header   = metadata.header;
    const auto  width    = header.coded_width().to_primitive(),
                height   = header.coded_height().to_primitive();
    upsample_chroma(colors, frame);
    auto pixels =
        rstd_try(apply_filters(rstd::move(colors), width, height, frame.filter, slopes, work));
    Surface image { width, height, rstd::move(pixels) };
    if (! target.direct && ! extra.is_empty())
        image.extra = rstd_try(collect_extra(extra.as_slice(), frame, work));
    if (frame.patches) rstd_try(apply_patches(image, frame, target, work));
    if (frame.splines) rstd_try(apply_splines(image, target, work));
    rstd_try(expand_surface(image, frame, work));
    if (frame.noise) rstd_try(apply_noise(image, frame, target, work));
    if (frame.dc_level) {
        target.pyramid[usize(frame.dc_level - 1)] = rstd::move(image.colors);
        return Ok(empty {});
    }
    if (frame.save_before) {
        if (! frame.displayed()) {
            image.before_color = true;
            target.rendered    = rstd::move(image);
            return Ok(empty {});
        }
        // The current frame may still read this slot while blending extra channels.
        target.pending_reference              = rstd_try(copy_surface(image, work));
        target.pending_reference.before_color = true;
    }
    rstd_try(convert_surface(image, frame));
    if (target.direct)
        return deliver_planes(rstd::move(extra), rstd::move(image.colors), header, target);
    target.rendered = rstd::move(image);
    return Ok(empty {});
}
} // namespace lijxl
