module;
#include <rstd/macro.hpp>
module lijxl:quant;
import lijxl;
import :common;
import :dct;
import :predict;
import :planes;
import :streams;

using namespace rstd::prelude;

namespace lijxl
{
enum class QuantMode
{
    Preset,
    Identity,
    Dct2,
    Dct4,
    Dct4x8,
    Afv,
    Dct,
    Raw
};

struct QuantBands {
    unsigned         count {};
    array<float, 16> values {};

    static constexpr auto make(auto... params) -> QuantBands {
        const array<float, sizeof...(params)> fields { static_cast<float>(params)... };
        QuantBands                            result { sizeof...(params) };
        for (usize i {}; i < fields.len(); ++i) result.values[i] = fields[i];
        return result;
    }

    auto read(Bits& bits, unsigned length, unsigned scaled) -> JxlResult<empty> {
        count = length;
        for (unsigned i = 0; i < count; ++i) {
            auto v           = rstd_try(bits.read_f16());
            values[usize(i)] = i < scaled ? v * 64.0f : v;
        }
        return Ok(empty {});
    }

    auto expand(unsigned start = 0) -> JxlResult<empty> {
        if (values[usize(start)] < 1e-8f) return Err(Error::InvalidData());
        for (unsigned i = start + 1; i < count; ++i) {
            auto& delta = values[usize(i)];
            delta       = values[usize(i - 1)] * (delta > 0 ? 1.0f + delta : 1.0f / (1.0f - delta));
            if (delta < 1e-8f || ! f32(delta).is_finite()) return Err(Error::InvalidData());
        }
        return Ok(empty {});
    }

    auto at(float position, unsigned start = 0) const -> float {
        const auto lower = static_cast<unsigned>(position);
        const auto index = start + lower;
        if (index >= count - 1) return values[usize(count - 1)];
        const auto lo    = values[usize(index)];
        const auto ratio = values[usize(index + 1)] / lo;
        return lo * f32(ratio).powf(f32(position - static_cast<float>(lower))).to_primitive();
    }

    auto weight(unsigned x, unsigned y, unsigned width, unsigned height) const -> float {
        if (count == 1) return values[usize()];
        const float scale = static_cast<float>(count - 1) / (1.4142135623730951f + 1e-6f);
        const float dx    = static_cast<float>(x) * (scale / static_cast<float>(width - 1));
        const float dy    = static_cast<float>(y) * (scale / static_cast<float>(height - 1));
        return at(rstd::num::mul_add(f32(dx), f32(dx), f32(dy * dy)).sqrt().to_primitive());
    }
};

struct QuantTable {
    using Bands = array<QuantBands, 3>;
    QuantMode mode { QuantMode::Dct };
    Bands     main {}, corner {}, special {};

    static auto preset(unsigned id) -> QuantTable {
        constexpr auto bands = [](auto... values) {
            return QuantBands::make(values...);
        };
        constexpr Bands square4 { bands(2200, 0, 0, 0),
                                  bands(392, 0, 0, 0),
                                  bands(112, -0.25, -0.25, -0.5) };
        constexpr Bands half4 {
            bands(2198.05055601638, -0.962696230207447, -0.761942530266668, -0.655114067077355),
            bands(764.365524864353, -0.926302008883669, -0.967522960359652, -0.278452908691681),
            bands(527.107573587542, -1.45943858112739, -1.45008209409787, -1.58437225119962)
        };
        switch (id) {
        case 0:
            return { QuantMode::Dct,
                     { bands(3150, 0, -0.4, -0.4, -0.4, -2),
                       bands(560, 0, -0.3, -0.3, -0.3, -0.3),
                       bands(512, -2, -1, 0, -1, -2) } };
        case 1:
            return { QuantMode::Identity,
                     {},
                     {},
                     { bands(280, 3160, 3160), bands(60, 864, 864), bands(18, 200, 200) } };
        case 2:
            return { QuantMode::Dct2,
                     {},
                     {},
                     { bands(3840, 2560, 1280, 640, 480, 300),
                       bands(960, 640, 320, 180, 140, 120),
                       bands(640, 320, 128, 64, 32, 16) } };
        case 3: return { QuantMode::Dct4, square4, {}, { bands(1, 1), bands(1, 1), bands(1, 1) } };
        case 4:
            return { QuantMode::Dct,
                     { bands(8996.87257118141,
                             -1.30007773933538,
                             -0.494245298245712,
                             -0.439093774457103,
                             -0.635010183269574,
                             -0.901772640508276,
                             -1.61620992398874),
                       bands(3191.48366296844,
                             -0.674245821041944,
                             -0.80745813428471,
                             -0.449258374848434,
                             -0.358654409810334,
                             -0.313223891118773,
                             -0.376150253157255),
                       bands(1157.50408145487,
                             -2.05314231658044,
                             -1.4,
                             -0.506871300333784,
                             -0.427087306247339,
                             -1.48568345392962,
                             -4.92091428844016) } };
        case 5:
            return { QuantMode::Dct,
                     { bands(15718.4083098252,
                             -1.025,
                             -0.98,
                             -0.9012,
                             -0.4,
                             -0.48819395464,
                             -0.421064,
                             -0.27),
                       bands(7305.7636810696,
                             -0.80419582123064,
                             -0.763303645748754,
                             -0.556603799901115,
                             -0.497853046588576,
                             -0.436995926835125,
                             -0.401808665262421,
                             -0.27321683125358),
                       bands(3803.53173721215,
                             -3.06073357980573,
                             -2.04132701324903,
                             -2.02356501597274,
                             -0.549538950995499,
                             -0.4,
                             -0.4,
                             -0.3) } };
        case 6:
            return { QuantMode::Dct,
                     { bands(7240.7734393502, -0.7, -0.7, -0.2, -0.2, -0.2, -0.5),
                       bands(1448.15468787004, -0.5, -0.5, -0.5, -0.2, -0.2, -0.2),
                       bands(506.854140754517, -1.4, -0.2, -0.5, -0.5, -1.5, -3.6) } };
        case 7:
            return { QuantMode::Dct,
                     { bands(16283.2494710649,
                             -1.78128453365594,
                             -1.63090590126535,
                             -1.03821790343135,
                             -0.85,
                             -0.7,
                             -0.9,
                             -1.23606385768496),
                       bands(5089.15750884922,
                             -0.320049391452787,
                             -0.353628499221614,
                             -0.3034,
                             -0.61,
                             -0.5,
                             -0.5,
                             -0.6),
                       bands(3397.77603275309,
                             -0.321327362693153,
                             -0.34507619223118,
                             -0.7034,
                             -0.9,
                             -1,
                             -1,
                             -1.17546055762652) } };
        case 8:
            return { QuantMode::Dct,
                     { bands(13844.970764423,
                             -0.971138,
                             -0.658,
                             -0.42026,
                             -0.22712,
                             -0.2206,
                             -0.226,
                             -0.6),
                       bands(4798.96408422074,
                             -0.611253089827671,
                             -0.837707865524914,
                             -0.790148620794986,
                             -0.269272745970483,
                             -0.382727694653886,
                             -0.229242226530915,
                             -0.207190988261996),
                       bands(1807.23694676096, -1.2, -1.2, -0.7, -0.7, -0.7, -0.4, -0.5) } };
        case 9: return { QuantMode::Dct4x8, half4, {}, { bands(1), bands(1), bands(1) } };
        case 10:
            return { QuantMode::Afv,
                     half4,
                     square4,
                     { bands(3072, 3072, 256, 256, 256, 414, 0, 0, 0),
                       bands(1024, 1024, 50, 50, 50, 58, 0, 0, 0),
                       bands(384, 384, 12, 12, 12, 22, -0.25, -0.25, -0.25) } };
        default: {
            const bool square   = id % 2 == 1;
            const auto multiple = (square ? 0.9 : 0.65) * (1u << ((id - 11) / 2));
            return { QuantMode::Dct,
                     { bands(multiple * (square ? 26629.073922049845 : 23629.073922049845),
                             -1.025,
                             -0.78,
                             -0.65012,
                             -0.190415740842865,
                             -0.20819395464,
                             -0.421064,
                             -0.327338455358487),
                       bands(multiple * (square ? 9311.323871001005 : 8611.323871001005),
                             -0.30419582123064,
                             -0.363303645748754,
                             -0.356603799901115,
                             -0.34430744554244,
                             -0.336995926835125,
                             -0.301808665262421,
                             -0.27321683125358),
                       bands(multiple * (square ? 4992.248644553863 : 4492.248644553863),
                             -1.2,
                             -1.2,
                             -0.8,
                             -0.7,
                             -0.7,
                             -0.4,
                             -0.5) } };
        }
        }
    }

    static auto read_distances(Bits& bits, Bands& bands) -> JxlResult<empty> {
        const auto count = 1 + rstd_try(bits.read(4));
        for (auto& channel : bands) {
            rstd_try(channel.read(bits, count, 1));
            if (channel.values[usize()] < 64.0f * 1e-8f) return Err(Error::InvalidData());
        }
        return Ok(empty {});
    }

    auto read(Bits& bits) -> JxlResult<empty> {
        if (mode != QuantMode::Dct) {
            constexpr array<unsigned, 6> lengths { 0u, 3u, 6u, 2u, 1u, 9u };
            const auto                   length = lengths[usize(static_cast<unsigned>(mode))];
            const auto                   scaled =
                mode == QuantMode::Dct4 || mode == QuantMode::Dct4x8 ? 0u : rstd::min(length, 6u);
            for (auto& channel : special) {
                rstd_try(channel.read(bits, length, scaled));
                if (mode != QuantMode::Afv)
                    for (unsigned i = 0; i < length; ++i)
                        if (channel.values[usize(i)] == 0) return Err(Error::InvalidData());
            }
            if (mode == QuantMode::Identity || mode == QuantMode::Dct2) return Ok(empty {});
        }
        rstd_try(read_distances(bits, main));
        if (mode == QuantMode::Afv) rstd_try(read_distances(bits, corner));
        return Ok(empty {});
    }

    auto afv(usize c, unsigned x, unsigned y) const -> float {
        const auto& extra = special[c];
        if (y & 1) return y == 1 && ! x ? extra.values[usize()] : main[c].weight(x, y / 2, 8, 4);
        if (x & 1)
            return x == 1 && ! y ? extra.values[usize(1)] : corner[c].weight(x / 2, y / 2, 4, 4);
        if (! x && ! y) return 1;
        if (x < 4 && y < 4) return extra.values[usize(1 + y / 2 + x)];

        constexpr array<float, 16> frequencies { 0.0f,
                                                 0.0f,
                                                 0.8517778890324296f,
                                                 5.37778436506804f,
                                                 0.0f,
                                                 0.0f,
                                                 4.734747904497923f,
                                                 5.449245381693219f,
                                                 1.6598270267479331f,
                                                 4.0f,
                                                 7.275749096817861f,
                                                 10.423227632456525f,
                                                 2.662932286148962f,
                                                 7.630657783650829f,
                                                 8.962388608184032f,
                                                 12.97166202570235f };
        const auto                 lo = frequencies[usize(2)], hi = frequencies[usize(15)];
        const auto                 freq = frequencies[usize(y / 2 * 4 + x / 2)];
        return extra.at((freq - lo) * 3.0f / (hi - lo + 1e-6f), 5);
    }

    auto weight(usize c, unsigned x, unsigned y, unsigned width, unsigned height) const -> float {
        const auto& params = special[c].values;
        switch (mode) {
        case QuantMode::Identity: return params[usize(x <= 1 && y <= 1 ? x + y : 0)];
        case QuantMode::Dct2: {
            const auto extent = rstd::cmp::max(x, y);
            const auto side   = extent >= 4 ? 4u : extent >= 2 ? 2u : 1u;
            return params[usize((side == 4 ? 4 : side == 2 ? 2 : 0) + (x >= side && y >= side))];
        }
        case QuantMode::Dct4: {
            const auto base = main[c].weight(x / 2, y / 2, 4, 4);
            return x <= 1 && y <= 1 && x + y ? base / params[usize(x + y - 1)] : base;
        }
        case QuantMode::Dct4x8: {
            const auto base = main[c].weight(x, y / 2, 8, 4);
            return ! x && y == 1 ? base / params[usize()] : base;
        }
        case QuantMode::Afv: return afv(c, x, y);
        default: return main[c].weight(x, y, width, height);
        }
    }

    auto fill(unsigned width, unsigned height, mut_ref<float[]> table) -> JxlResult<empty> {
        usize pos {};
        for (usize c {}; c < usize(3); ++c) {
            if (main[c].count) rstd_try(main[c].expand());
            if (mode == QuantMode::Afv) {
                rstd_try(corner[c].expand());
                rstd_try(special[c].expand(5));
            }
            for (unsigned y = 0; y < height; ++y) {
                for (unsigned x = 0; x < width; ++x) {
                    const auto w = weight(c, x, y, width, height);
                    if (! (w >= 1e-8f && w < 1e8f)) return Err(Error::InvalidData());
                    table[pos++] = 1.0f / w;
                }
            }
        }
        return Ok(empty {});
    }
};

class Quantization {
    static constexpr array<unsigned, Strategy::count> indices { 0u,  1u,  2u,  3u,  4u,  5u,  6u,
                                                                6u,  7u,  7u,  8u,  8u,  9u,  9u,
                                                                10u, 10u, 10u, 10u, 11u, 12u, 12u,
                                                                13u, 14u, 14u, 15u, 16u, 16u };

    array<Buffer<float>, 17> tables {};
    float                    inverse_scale {};

    static auto read_raw(Bits&                         bits,
                         unsigned                      width,
                         unsigned                      height,
                         Workspace&                    work,
                         const Option<PredictionTree>& tree,
                         unsigned                      stream,
                         mut_ref<float[]>              table) -> JxlResult<empty> {
        const auto denominator = rstd_try(bits.read_f16());
        if (denominator < 1e-8f) return Err(Error::InvalidData());
        auto planes = rstd_try(Planes::make(3, work));
        for (auto& plane : planes.channels) {
            plane.width  = width;
            plane.height = height;
        }
        rstd_try(read_modular_stream(bits, tree, stream, planes, 8, work));
        if (planes.channels.len() != usize(3)) return Err(Error::InvalidData());
        usize offset {};
        for (const auto& plane : planes.channels) {
            if (plane.width != width || plane.height != height ||
                plane.samples.len() != usize(width * height))
                return Err(Error::InvalidData());
            for (auto sample : plane.samples) {
                if (sample <= 0) return Err(Error::InvalidData());
                if (! table.is_empty()) {
                    const auto value = static_cast<float>(sample) * denominator;
                    if (value > 1e8f || value <= 1e-8f) return Err(Error::InvalidData());
                    table[offset++] = value;
                }
            }
        }
        return Ok(empty {});
    }

public:
    static auto adjust(int sample, float bias, float numerator) -> float {
        if (! sample) return 0;
        if (sample == 1) return bias;
        if (sample == -1) return -bias;
        const auto value = static_cast<float>(sample);
        return value - numerator / value;
    }

    array<float, 3> dc {};
    float           scale {};

    static constexpr array<float, 3> default_dc { 1.0f / 4096, 1.0f / 512, 1.0f / 256 };
    static constexpr Fields          global_fields { Field { 11, 1 },
                                                     Field { 11, 2049 },
                                                     Field { 12, 4097 },
                                                     Field { 16, 8193 } };
    static constexpr Fields          dc_fields { Field { 0, 16 },
                                                 Field { 5, 1 },
                                                 Field { 8, 1 },
                                                 Field { 16, 1 } };
    static auto                      read_dc(Bits& bits) -> JxlResult<array<float, 3>> {
        auto weights = default_dc;
        if (! rstd_try(bits.read(1))) {
            for (auto& value : weights) {
                value = rstd_try(bits.read_f16()) / 128.0f;
                if (value < 1e-8f) return Err(Error::InvalidData());
            }
        }
        return Ok(weights);
    }

    static auto read(Bits& bits, array<float, 3> weights) -> JxlResult<Quantization> {
        const auto   global   = rstd_try(bits.field(global_fields));
        const auto   quant_dc = rstd_try(bits.field(dc_fields));
        Quantization result;
        result.scale         = static_cast<float>(global) / 65536.0f;
        result.inverse_scale = 1.0f / result.scale;
        const auto factor    = result.inverse_scale / static_cast<float>(quant_dc);
        for (usize c {}; c < weights.len(); ++c) result.dc[c] = weights[c] * factor;
        return Ok(rstd::move(result));
    }

    auto read_ac(Bits&                         bits,
                 unsigned                      used_strategies,
                 Workspace&                    work,
                 const Option<PredictionTree>& tree,
                 unsigned                      dc_groups) -> JxlResult<empty> {
        const bool defaults = rstd_try(bits.read(1));
        unsigned   needed   = 0;
        for (unsigned i = 0; i < Strategy::count; ++i)
            if (used_strategies & (1u << i)) needed |= 1u << indices[usize(i)];

        // The first strategy of each table gives the narrow-by-tall RAW image dimensions.
        for (unsigned kind = 0; kind < Strategy::count; ++kind) {
            const auto id = indices[usize(kind)];
            if (kind && id == indices[usize(kind - 1)]) continue;
            const Strategy layout { kind };
            const bool     used = needed & (1u << id);
            const auto     mode =
                defaults ? QuantMode::Preset : static_cast<QuantMode>(rstd_try(bits.read(3)));
            if (mode == QuantMode::Preset && ! used) continue;
            auto& table = tables[usize(id)];
            if (used) table = rstd_try(work.make<float>(usize(3 * layout.size())));
            const auto width = layout.width() * 8, height = layout.height() * 8;
            if (mode == QuantMode::Raw) {
                rstd_try(read_raw(
                    bits, width, height, work, tree, 1 + 3 * dc_groups + id, table.deref_mut()));
                continue;
            }
            if (mode != QuantMode::Preset && mode != QuantMode::Dct && layout.size() != 64)
                return Err(Error::InvalidData());
            auto params = mode == QuantMode::Preset ? QuantTable::preset(id) : QuantTable { mode };
            if (mode != QuantMode::Preset) rstd_try(params.read(bits));
            // Coefficients are stored with the longer dimension contiguous.
            if (used) rstd_try(params.fill(height, width, table.deref_mut()));
        }
        return Ok(empty {});
    }

    void dequantize(Strategy         strategy,
                    unsigned         quant,
                    float            x_multiplier,
                    float            b_multiplier,
                    float            x_correlation,
                    float            b_correlation,
                    slice<float>     biases,
                    slice<int>       input,
                    mut_ref<float[]> output) const {
        const auto  table   = tables[usize(indices[usize(strategy.kind)])].as_slice();
        const auto  size    = usize(strategy.size());
        const float factor  = inverse_scale / static_cast<float>(quant);
        const float scale_x = x_multiplier * factor, scale_b = b_multiplier * factor;
        const auto  numerator = biases[usize(3)];
        for (usize i {}; i < size; ++i) {
            const auto yi = size + i, bi = size + yi;
            const auto y = adjust(input[yi], biases[usize(1)], numerator) * (factor * table[yi]);
            const auto x = adjust(input[i], biases[usize()], numerator) * (scale_x * table[i]);
            const auto b = adjust(input[bi], biases[usize(2)], numerator) * (scale_b * table[bi]);
            output[i]    = madd(x_correlation, y, x);
            output[yi]   = y;
            output[bi]   = madd(b_correlation, y, b);
        }
    }
};
} // namespace lijxl
