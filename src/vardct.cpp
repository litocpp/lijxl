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
        const auto strategy = block.strategy;
        const auto count    = usize(strategy.size());
        const auto width    = frame.metadata.header.coded_width().to_primitive();
        const auto height   = frame.metadata.header.coded_height().to_primitive();
        const auto stride   = strategy.width() * 8;
        const auto rows     = rstd::min(strategy.height() * 8, height - by * 8);
        const auto columns  = rstd::min(stride, width - bx * 8);
        const auto offset   = low.index(bx, by);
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
            const auto dc = low.dc[c].as_slice();
            rstd_try(inverse.transform(strategy,
                                       dequantized.deref_mut().subslice(c * count, count),
                                       dc.subslice(offset, dc.len() - offset),
                                       low.width,
                                       samples.deref_mut()));
            for (unsigned y = 0; y < rows; ++y) {
                auto dest = usize(by * 8 + y) * usize(width) + usize(bx * 8);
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
                auto buffer =
                    coefficients.deref_mut().subslice(usize(), usize(3 * block.strategy.size()));
                for (auto& v : buffer) v = 0;
                for (usize i {}; i < passes.len(); ++i)
                    rstd_try(readers[i].block(sections[i],
                                              contexts,
                                              x,
                                              y,
                                              block.strategy,
                                              block.dc_context,
                                              block.quant,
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
    Buffer<Plane>       alpha;
    Buffer<float>       slopes;
};

auto read_raster(const Frame& frame, const FrameTarget& target, Workspace& work)
    -> JxlResult<RasterData> {
    const auto& header = frame.metadata.header;
    const auto& grid   = frame.grid;
    const auto  depth  = header.bits_per_sample.to_primitive();
    Bits        bits(frame.sections[usize()]);
    const auto  weights  = rstd_try(Quantization::read_dc(bits));
    auto        quant    = rstd_try(Quantization::read(bits, weights));
    const auto  contexts = rstd_try(BlockContexts::read(bits, work));
    const auto  model    = rstd_try(Correlation::read(bits));
    auto        modular  = rstd_try(ModularImage::read(bits, frame, work));
    const bool  single   = frame.sections.len() == usize(1);
    if (! single && (modular.has_samples || ! header.alpha)) rstd_try(finish_section(bits, true));
    Tiles tiles { frame, modular, work };
    rstd_try(tiles.prepare());
    auto low = rstd_try(LowFrequency::make(header, frame.filter, work));
    if (frame.use_dc) {
        const auto& source = target.pyramid[usize(frame.dc_level)];
        if (source.len() != low.blocks.len()) return Err(Error::InvalidData());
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
                  raster.alpha.as_slice(),
                  frame,
                  raster.slopes.as_slice(),
                  target,
                  work);
}
} // namespace lijxl
