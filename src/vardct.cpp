module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :dct;
import :hf;
import :inverse;
import :lf;
import :predict;
import :quant;
import :render;
import :streams;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
struct Reconstruction {
    const Frame&         frame;
    const LowFrequency&  low;
    const Quantization&  quant;
    const BlockContexts& contexts;
    InverseDct           inverse;
    Buffer<int>          coefficients;
    Buffer<float>        dequantized;
    Buffer<float>        samples;
    Buffer<FilterPixel>  colors;

    auto draw(const DctBlock& block, unsigned bx, unsigned by) -> JxlResult<empty> {
        const auto          strategy = block.strategy;
        const auto          count    = usize(strategy.size());
        const auto          width    = frame.metadata.header.coded_width().to_primitive();
        const auto          height   = frame.metadata.header.coded_height().to_primitive();
        const auto          stride   = strategy.width() * 8;
        const BlockPosition pos(bx, by, frame.chroma);
        quant.dequantize(strategy,
                         block.quant,
                         frame.x_multiplier,
                         frame.b_multiplier,
                         block.correlation_x,
                         block.correlation_b,
                         frame.metadata.opsin.quant_biases.as_slice(),
                         coefficients.as_slice(),
                         dequantized.deref_mut());
        for (usize c {}; c < usize(3); ++c) {
            const bool luma = c == usize(1);
            if (! luma && ! pos.has_chroma) continue;
            const auto x0 = luma ? pos.x : pos.cx;
            const auto y0 = luma ? pos.y : pos.cy;
            const auto w  = luma ? width : frame.chroma.width(width);
            const auto h  = luma ? height : frame.chroma.height(height);
            if (x0 * 8 >= w || y0 * 8 >= h) continue;
            const auto columns = rstd::min(stride, w - x0 * 8);
            const auto rows    = rstd::min(strategy.height() * 8, h - y0 * 8);
            const auto dc      = low.dc[c].as_slice();
            const auto offset  = usize(y0) * usize(low.plane_width(c)) + usize(x0);
            rstd_try(inverse.transform(strategy,
                                       dequantized.deref_mut().subslice(c * count, count),
                                       dc.subslice(offset, dc.len() - offset),
                                       low.plane_width(c),
                                       samples.deref_mut()));
            for (unsigned y = 0; y < rows; ++y) {
                auto dest = usize(y0 * 8 + y) * usize(width) + usize(x0 * 8);
                for (unsigned x = 0; x < columns; ++x)
                    colors[dest++][c] = samples[usize(y * stride + x)];
            }
        }
        return Ok(empty {});
    }

    auto decode_group(unsigned        index,
                      mut_ref<Bits[]> sections,
                      slice<HFPass>   passes,
                      unsigned        histograms,
                      Workspace&      work) -> JxlResult<empty> {
        const auto rect    = low.group(index, 32);
        auto       readers = rstd_try(work.reserve<HFReader>(passes.len()));
        for (usize i {}; i < passes.len(); ++i)
            readers.push(rstd_try(HFReader::begin(
                sections[i], passes[i], histograms, rect.width, rect.height, work)));
        for (unsigned y = 0; y < rect.height; ++y) {
            for (unsigned x = 0; x < rect.width; ++x) {
                const auto& block = low.blocks[low.index(rect.left + x, rect.top + y)];
                if (! block.quant) continue;
                const BlockPosition pos(x, y, frame.chroma);
                // AC context uses the channel column in the current luma row.
                const auto chroma_quant =
                    low.blocks[low.index(rect.left + pos.cx, rect.top + y)].quant;
                auto buffer =
                    coefficients.deref_mut().subslice(usize(), usize(3 * block.strategy.size()));
                for (auto& v : buffer) v = 0;
                for (usize i {}; i < passes.len(); ++i)
                    rstd_try(readers[i].block(sections[i],
                                              contexts,
                                              pos,
                                              block.strategy,
                                              block.dc_context,
                                              block.quant,
                                              chroma_quant,
                                              frame.grid.passes.shifts[i],
                                              buffer));
                rstd_try(draw(block, rect.left + x, rect.top + y));
            }
        }
        for (const auto& reader : readers) rstd_try(reader.finish());
        return Ok(empty {});
    }
};

auto decode_groups(Bits&                bits,
                   const Frame&         frame,
                   LowFrequency&        low,
                   Quantization&        quant,
                   const BlockContexts& contexts,
                   Tiles&               tiles,
                   Workspace&           work) -> JxlResult<Buffer<FilterPixel>> {
    const auto& grid   = frame.grid;
    const auto  groups = grid.groups_x * grid.groups_y;
    const bool  single = frame.sections.len() == usize(1);
    if (! single) bits = Bits(frame.sections[usize(grid.first_group() - 1)]);
    rstd_try(quant.read_ac(bits, low.strategies, work, tiles.image.tree, grid.dc_groups));
    const auto histograms =
        1 + rstd_try(bits.read(32u - u32(groups - 1).leading_zeros().to_primitive()));
    if (histograms > groups) return Err(Error::InvalidData());
    const auto count  = usize(grid.passes.count);
    auto       passes = rstd_try(work.reserve<HFPass>(count));
    for (usize i {}; i < count; ++i)
        passes.push(rstd_try(HFPass::read(bits, contexts, low.strategies, histograms, work)));
    if (! single) rstd_try(finish_section(bits));

    const auto     area = usize(frame.metadata.header.coded_width().to_primitive()) *
                          usize(frame.metadata.header.coded_height().to_primitive());
    Reconstruction image { frame,
                           low,
                           quant,
                           contexts,
                           rstd_try(InverseDct::make(low.strategies, work)),
                           rstd_try(work.make<int>(usize(3 * low.max_size))),
                           rstd_try(work.make<float>(usize(3 * low.max_size))),
                           rstd_try(work.make<float>(usize(low.max_size))),
                           rstd_try(work.make<FilterPixel>(area)) };
    auto           sections = rstd_try(work.reserve<Bits>(count));
    for (unsigned group = 0; group < groups; ++group) {
        sections.clear();
        for (unsigned pass = 0; pass < grid.passes.count; ++pass) {
            const auto id = grid.first_group() + pass * groups + group;
            sections.push(single ? bits : Bits(frame.sections[usize(id)]));
        }
        rstd_try(
            image.decode_group(group, sections.deref_mut(), passes.as_slice(), histograms, work));
        for (unsigned pass = 0; pass < grid.passes.count; ++pass) {
            auto& section = sections[usize(pass)];
            rstd_try(tiles.read(section, false, pass, group));
            rstd_try(finish_section(section));
        }
    }
    return Ok(rstd::move(image.colors));
}

struct RasterData {
    Buffer<FilterPixel> colors;
    Buffer<Plane>       extra;
    Buffer<float>       slopes;
};

auto read_raster(const Frame& frame, FrameTarget& target, Workspace& work)
    -> JxlResult<RasterData> {
    const auto& header = frame.metadata.header;
    const auto& grid   = frame.grid;
    const auto  depth  = header.bits_per_sample.to_primitive();
    Bits        bits(frame.sections[usize()]);
    rstd_try(read_features(bits, frame, target, work));
    const auto weights  = rstd_try(Quantization::read_dc(bits));
    auto       quant    = rstd_try(Quantization::read(bits, weights));
    const auto contexts = rstd_try(BlockContexts::read(bits, work));
    const auto model    = rstd_try(Correlation::read(bits));
    target.spline_x     = model.x;
    target.spline_b     = model.b;
    auto       modular  = rstd_try(ModularImage::read(bits, frame, work));
    const bool single   = frame.sections.len() == usize(1);
    if (! single && (modular.has_samples || frame.metadata.extra.is_empty()))
        rstd_try(finish_section(bits, true));
    Tiles tiles { frame, modular, work };
    rstd_try(tiles.prepare());
    auto low = rstd_try(LowFrequency::make(frame, work));
    if (frame.use_dc) {
        const auto& source = target.pyramid[usize(frame.dc_level)];
        if (frame.chroma.subsampled() || source.len() != low.blocks.len())
            return Err(Error::InvalidData());
        for (usize i {}; i < source.len(); ++i)
            for (usize c {}; c < usize(3); ++c) low.dc[c][i] = source[i][c];
    }
    for (unsigned i = 0; i < grid.dc_groups; ++i) {
        if (! single) bits = Bits(frame.sections[usize(1 + i)]);
        const auto rect = low.group(i, 256);
        if (! frame.use_dc)
            rstd_try(
                low.read_dc(bits, modular.tree, 1 + i, rect, depth, contexts, quant, model, work));
        rstd_try(tiles.read(bits, true, 0, i));
        rstd_try(low.read_layout(bits,
                                 modular.tree,
                                 1 + 2 * grid.dc_groups + i,
                                 rect,
                                 depth,
                                 frame.filter,
                                 quant,
                                 model,
                                 work));
        if (! single) rstd_try(finish_section(bits));
    }
    if (! frame.use_dc && ! frame.skip_smoothing) rstd_try(low.smooth(quant.dc, work));
    auto colors = rstd_try(decode_groups(bits, frame, low, quant, contexts, tiles, work));
    rstd_try(modular.restore(depth, work));
    return Ok(RasterData {
        rstd::move(colors), rstd::move(modular.full.channels), rstd::move(low.slopes) });
}
} // namespace

auto decode_vardct(const Frame& frame, FrameTarget& target, Workspace& work) -> JxlResult<empty> {
    auto raster = rstd_try(read_raster(frame, target, work));
    return render(rstd::move(raster.colors),
                  raster.extra.as_slice(),
                  frame,
                  raster.slopes.as_slice(),
                  target,
                  work);
}
} // namespace lijxl
