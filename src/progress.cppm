module;
#include <rstd/macro.hpp>
module lijxl:progress;
import lijxl;
import :common;
import :planes;
import :predict;
import :streams;
import :hf;
import :lf;
import :quant;
using namespace rstd::prelude;

namespace lijxl
{
struct Progress {
    ModularImage    image;
    array<float, 3> weights {};
    LowFrequency    low {};
    Quantization    quant;
    BlockContexts   contexts;
    Buffer<HFPass>  passes;
    Buffer<int>     coefficients;
    unsigned        histograms {}, completed {};
    bool            started {};

    auto restore(const Frame& frame, unsigned count, Workspace& work) -> JxlResult<Planes> {
        const auto depth = frame.metadata.header.bits_per_sample.to_primitive();
        completed        = count;
        started          = true;
        if (count == frame.grid.passes.count) {
            rstd_try(image.restore(depth, work));
            return Ok(rstd::move(image.full));
        }
        // Inverse modular transforms consume planes. Keep the originals for the next pass.
        auto copy = rstd_try(
            Planes::make(static_cast<unsigned>(image.full.channels.len().to_primitive()), work));
        copy.meta = image.full.meta;
        for (usize i {}; i < copy.channels.len(); ++i) {
            const auto& p       = image.full.channels[i];
            auto        samples = rstd_try(work.reserve<int>(p.samples.len()));
            samples.extend_from_slice(p.samples.as_slice());
            copy.channels[i] = Plane { p.width, p.height, rstd::move(samples), p.hshift, p.vshift };
        }
        rstd_try(image.global.undo(copy, depth, work));
        return Ok(rstd::move(copy));
    }
};

auto decode_vardct(const Frame&, FrameTarget&, Workspace&, Progress&, unsigned) -> JxlResult<empty>;
auto decode_modular(const Frame&, FrameTarget&, Workspace&, Progress&, unsigned)
    -> JxlResult<empty>;
} // namespace lijxl
