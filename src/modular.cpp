module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :progress;
import :planes;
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
    const auto  colors   = usize(frame.color_planes());
    if (planes.len() != colors + metadata.extra.len()) return Err(Error::InvalidData());
    for (usize c {}; c < colors; ++c) {
        const auto layout = color_layout(frame, c);
        if (! planes[c].same_layout(layout) ||
            planes[c].samples.len() != usize(layout.width) * usize(layout.height))
            return Err(Error::InvalidData());
    }
    auto               values = rstd_try(work.make<FilterPixel>(count));
    const SampleFormat format(header.bits_per_sample, header.exponent_bits_per_sample);
    if (frame.chroma.subsampled()) {
        for (usize c {}; c < usize(3); ++c) {
            const auto& plane = planes[c];
            usize       i {};
            for (unsigned y = 0; y < plane.height; ++y) {
                auto dest = usize(y) * usize(width);
                for (unsigned x = 0; x < plane.width; ++x)
                    values[dest++][c] = format.decode(plane.samples[i++]);
            }
        }
        return Ok(rstd::move(values));
    }
    for (usize i {}; i < count; ++i) {
        if (metadata.xyb) {
            const auto y = planes[usize()].samples[i];
            const auto b = static_cast<int>(Wide(planes[usize(2)].samples[i]) + y);
            values[i] =
                FilterPixel { static_cast<float>(planes[usize(1)].samples[i]) * weights[usize()],
                              static_cast<float>(y) * weights[usize(1)],
                              static_cast<float>(b) * weights[usize(2)] };
        } else {
            for (usize c {}; c < usize(3); ++c)
                values[i][c] = format.decode(planes[colors == usize(1) ? usize() : c].samples[i]);
        }
    }
    return Ok(rstd::move(values));
}

} // namespace

auto decode_modular(const Frame& frame,
                    FrameTarget& target,
                    Workspace&   work,
                    Progress&    progress,
                    unsigned     passes) -> JxlResult<empty> {
    const auto& metadata = frame.metadata;
    const auto& header   = metadata.header;
    const auto& grid     = frame.grid;
    Bits        bits(frame.sections[usize()]);
    if (! progress.started) {
        rstd_try(read_features(bits, frame, target, work));
        progress.weights = rstd_try(Quantization::read_dc(bits));
        progress.image   = rstd_try(ModularImage::read(bits, frame, work));
    }
    auto& image = progress.image;
    auto& full  = image.full;
    if (frame.sections.len() == usize(1)) {
        if (image.first != full.channels.len()) return Err(Error::InvalidData());
        rstd_try(finish_section(bits));
    } else {
        // A global section without samples can still include an unused local tree.
        if (! progress.started && image.has_samples) rstd_try(finish_section(bits, true));
        const bool direct = target.direct && target.capture.is_none() && ! progress.started &&
                            ! frame.dc_level && ! metadata.xyb && ! frame.ycbcr &&
                            ! frame.filter.enabled() && image.global.independent_tiles() &&
                            image.first == usize(full.meta);
        Tiles      tiles { frame, image, work };
        if (direct) {
            tiles.output = Some(target.output);
            tiles.window = target.window;
        }
        rstd_try(tiles.prepare(! progress.started));
        if (! frame.sections[usize(1 + grid.dc_groups)].is_empty())
            return Err(Error::InvalidData());
        for (unsigned pass = progress.started ? progress.completed + 1 : 0; pass <= passes;
             ++pass) {
            const bool dc    = pass == 0;
            const auto count = dc ? grid.dc_groups : grid.groups_x * grid.groups_y;
            const auto start = dc ? 1u : grid.first_group() + (pass - 1) * count;
            for (unsigned i = 0; i < count; ++i) {
                if (direct && ! dc) {
                    const auto left = i % grid.groups_x * grid.group_dim;
                    const auto top  = i / grid.groups_x * grid.group_dim;
                    const auto w =
                        rstd::min(grid.group_dim, header.coded_width().to_primitive() - left);
                    const auto h =
                        rstd::min(grid.group_dim, header.coded_height().to_primitive() - top);
                    if (tile_bounds(left,
                                    top,
                                    w,
                                    h,
                                    header,
                                    target.window,
                                    target.output.width,
                                    target.output.height)
                            .empty())
                        continue;
                }
                Bits section(frame.sections[usize(start + i)]);
                rstd_try(tiles.read(section, dc, dc ? 0 : pass - 1, i));
                rstd_try(finish_section(section));
            }
        }
        if (direct) return Ok(empty {});
    }
    auto       restored = rstd_try(progress.restore(frame, passes, work));
    const auto planes   = restored.channels.as_slice();
    if (target.direct && ! frame.dc_level && ! metadata.xyb && ! frame.ycbcr &&
        ! frame.filter.enabled())
        return deliver_planes(rstd::move(restored.channels), {}, header, target);
    auto colors = rstd_try(collect_colors(planes, frame, progress.weights, work));
    restored.erase(0, frame.color_planes());
    return render(rstd::move(colors), rstd::move(restored.channels), frame, {}, target, work);
}
} // namespace lijxl
