module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :predict;
import :streams;
import :quant;
import :output;
import :render;
import :channels;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
auto collect_colors(slice<Plane>    planes,
                    const Frame&    frame,
                    array<float, 3> weights,
                    Workspace&      work) -> JxlResult<Buffer<FilterPixel>> {
    const auto& metadata = frame.metadata;
    const auto& header   = metadata.header;
    const auto  width    = header.coded_width().to_primitive(),
                height   = header.coded_height().to_primitive();
    const auto  count    = usize(width) * usize(height);
    const auto  colors   = header.grayscale && ! metadata.xyb ? usize(1) : usize(3);
    if (planes.len() != colors + metadata.extra.len()) return Err(Error::InvalidData());
    for (usize c {}; c < colors; ++c) {
        const auto layout = color_layout(frame, c);
        if (! planes[c].same_layout(layout) ||
            planes[c].samples.len() != usize(layout.width) * usize(layout.height))
            return Err(Error::InvalidData());
    }
    auto        values = rstd_try(work.make<FilterPixel>(count));
    const float scale =
        1.0f / static_cast<float>((1u << header.bits_per_sample.to_primitive()) - 1);
    if (frame.chroma.subsampled()) {
        for (usize c {}; c < usize(3); ++c) {
            const auto& plane = planes[c];
            usize       i {};
            for (unsigned y = 0; y < plane.height; ++y) {
                auto dest = usize(y) * usize(width);
                for (unsigned x = 0; x < plane.width; ++x)
                    values[dest++][c] = static_cast<float>(plane.samples[i++]) * scale;
            }
        }
        return Ok(rstd::move(values));
    }
    for (usize i {}; i < count; ++i) {
        if (metadata.xyb) {
            const auto y = planes[usize()].samples[i];
            const auto b = Wide(planes[usize(2)].samples[i]) + y;
            values[i] =
                FilterPixel { static_cast<float>(planes[usize(1)].samples[i]) * weights[usize()],
                              static_cast<float>(y) * weights[usize(1)],
                              static_cast<float>(b) * weights[usize(2)] };
        } else {
            for (usize c {}; c < usize(3); ++c)
                values[i][c] =
                    static_cast<float>(planes[header.grayscale ? usize() : c].samples[i]) * scale;
        }
    }
    return Ok(rstd::move(values));
}

} // namespace

auto decode_modular(const Frame& frame, FrameTarget& target, Workspace& work) -> JxlResult<empty> {
    const auto& metadata = frame.metadata;
    const auto& header   = metadata.header;
    const auto& grid     = frame.grid;
    Bits        bits(frame.sections[usize()]);
    rstd_try(read_features(bits, frame, target, work));
    const auto weights = rstd_try(Quantization::read_dc(bits));
    auto       image   = rstd_try(ModularImage::read(bits, frame, work));
    auto&      full    = image.full;
    if (frame.sections.len() == usize(1)) {
        if (image.first != full.channels.len()) return Err(Error::InvalidData());
        rstd_try(finish_section(bits));
    } else {
        // A global section without samples can still include an unused local tree.
        if (image.has_samples) rstd_try(finish_section(bits, true));
        const bool direct = target.direct && ! frame.dc_level && ! metadata.xyb && ! frame.ycbcr &&
                            ! frame.filter.enabled() && image.global.independent_tiles() &&
                            image.first == usize(full.meta);
        Tiles      tiles { frame, image, work };
        if (direct) tiles.output = Some(target.output);
        rstd_try(tiles.prepare());
        if (! frame.sections[usize(1 + grid.dc_groups)].is_empty())
            return Err(Error::InvalidData());
        for (unsigned pass = 0; pass <= grid.passes.count; ++pass) {
            const bool dc    = pass == 0;
            const auto count = dc ? grid.dc_groups : grid.groups_x * grid.groups_y;
            const auto start = dc ? 1u : grid.first_group() + (pass - 1) * count;
            for (unsigned i = 0; i < count; ++i) {
                Bits section(frame.sections[usize(start + i)]);
                rstd_try(tiles.read(section, dc, dc ? 0 : pass - 1, i));
                rstd_try(finish_section(section));
            }
        }
        if (direct) return Ok(empty {});
    }
    rstd_try(image.restore(header.bits_per_sample.to_primitive(), work));
    const auto planes = full.channels.as_slice();
    if (target.direct && ! frame.dc_level && ! metadata.xyb && ! frame.ycbcr &&
        ! frame.filter.enabled())
        return write_planes(planes, 0, 0, header, target.output);
    auto       colors = rstd_try(collect_colors(planes, frame, weights, work));
    const auto extra  = planes.subslice(planes.len() - metadata.extra.len(), metadata.extra.len());
    return render(rstd::move(colors), extra, frame, {}, target, work);
}
} // namespace lijxl
