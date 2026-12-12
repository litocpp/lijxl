module lijxl:dct_transform;
import lijxl;
import :common;
import :dct;

using namespace rstd::prelude;

namespace lijxl
{
class DctTransform {
    unsigned          strategies_ {};
    array<float, 256> rotations_ {};
    array<float, 64>  resampling_ {};

    // The inverse uses a unit DC basis. The forward transform divides by N once per axis.
    template<bool forward, rstd::size_t n>
    void butterfly(array<float, n>& v) const {
        constexpr auto     root_two = f32::consts::SQRT_2.to_primitive();
        constexpr unsigned half     = n / 2;
        if constexpr (n == 2) {
            const auto a = v[usize()], b = v[usize(1)];
            v[usize()]  = a + b;
            v[usize(1)] = a - b;
        } else if constexpr (n > 2) {
            array<float, half> even, odd;
            for (unsigned i = 0; i < half; ++i) {
                if constexpr (forward) {
                    const auto a = v[usize(i)], b = v[usize(n - i - 1)];
                    even[usize(i)] = a + b;
                    odd[usize(i)]  = (a - b) * rotations_[usize(half + i)];
                } else {
                    even[usize(i)] = v[usize(2 * i)];
                    const auto b   = v[usize(2 * i + 1)];
                    odd[usize(i)]  = i ? b + v[usize(2 * i - 1)] : b * root_two;
                }
            }
            butterfly<forward>(even);
            butterfly<forward>(odd);
            for (unsigned i = 0; i < half; ++i) {
                const auto a = even[usize(i)], b = odd[usize(i)];
                if constexpr (forward) {
                    v[usize(2 * i)]     = a;
                    v[usize(2 * i + 1)] = i == 0          ? madd(b, root_two, odd[usize(1)])
                                          : i + 1 == half ? b
                                                          : b + odd[usize(i + 1)];
                } else {
                    const auto factor   = rotations_[usize(half + i)];
                    v[usize(i)]         = madd(factor, b, a);
                    v[usize(n - i - 1)] = madd(-factor, b, a);
                }
            }
        }
    }

    template<bool forward, unsigned n = forward ? 1 : 4>
    void lines(unsigned length, unsigned count, const auto& read, const auto& write) const {
        if constexpr (n < (forward ? 32 : 256)) {
            if (length != n) return lines<forward, n * 2>(length, count, read, write);
        }
        for (unsigned line = 0; line < count; ++line) {
            array<float, n> v;
            for (unsigned i = 0; i < n; ++i) v[usize(i)] = read(line, i);
            butterfly<forward>(v);
            constexpr auto scale = forward ? 1.0f / n : 1.0f;
            for (unsigned i = 0; i < n; ++i) write(line, i, v[usize(i)] * scale);
        }
    }

    // The longer axis is contiguous. For square blocks the vertical frequency varies fastest.
    static auto index(unsigned w, unsigned h, unsigned x, unsigned y) noexcept -> usize {
        return usize(w > h ? y * w + x : x * h + y);
    }

    void restore_low(unsigned         w,
                     unsigned         h,
                     slice<float>     dc,
                     unsigned         stride,
                     mut_ref<float[]> coefficients,
                     mut_ref<float[]> scratch) const {
        if (w == 1 && h == 1) {
            coefficients[usize()] = dc[usize()];
            return;
        }
        lines<true>(
            h,
            w,
            [&](unsigned x, unsigned y) {
                return dc[usize(y) * usize(stride) + usize(x)];
            },
            [&](unsigned x, unsigned y, float value) {
                scratch[usize(y * w + x)] = value;
            });
        lines<true>(
            w,
            h,
            [&](unsigned y, unsigned x) {
                return scratch[usize(y * w + x)];
            },
            [&](unsigned y, unsigned x, float value) {
                const auto sx = resampling_[usize(w + x)], sy = resampling_[usize(h + y)];
                coefficients[index(8 * w, 8 * h, x, y)] = w > h ? value * sy * sx : value * sx * sy;
            });
    }

    void inverse(unsigned         w,
                 unsigned         h,
                 mut_ref<float[]> coeff,
                 mut_ref<float[]> out,
                 unsigned         origin,
                 unsigned         stride) const {
        lines<false>(
            w,
            h,
            [&](unsigned y, unsigned x) {
                return coeff[index(w, h, x, y)];
            },
            [&](unsigned y, unsigned x, float value) {
                coeff[index(w, h, x, y)] = value;
            });
        lines<false>(
            h,
            w,
            [&](unsigned x, unsigned y) {
                return coeff[index(w, h, x, y)];
            },
            [&](unsigned x, unsigned y, float value) {
                out[usize(origin + y * stride + x)] = value;
            });
    }

    static auto expand(float a, float b, float c, float d) -> array<float, 4> {
        return { a + b + c + d, a + b - c - d, a - b + c - d, a - b - c + d };
    }

    static void pairs(mut_ref<float[]> coeff, mut_ref<float[]> out) {
        for (unsigned step = 1; step <= 4; step *= 2) {
            for (unsigned y = 0; y < step; ++y) {
                for (unsigned x = 0; x < step; ++x) {
                    const auto i      = y * 8 + x;
                    const auto values = expand(coeff[usize(i)],
                                               coeff[usize(i + step)],
                                               coeff[usize(i + 8 * step)],
                                               coeff[usize(i + 9 * step)]);
                    for (unsigned k = 0; k < 4; ++k)
                        out[usize(2 * i + (k / 2) * 8 + k % 2)] = values[usize(k)];
                }
            }
            if (step < 4)
                for (unsigned y = 0; y < step * 2; ++y)
                    for (unsigned x = 0; x < step * 2; ++x)
                        coeff[usize(y * 8 + x)] = out[usize(y * 8 + x)];
        }
    }

    static auto gather(slice<float> coeff, unsigned start, unsigned width, float dc)
        -> array<float, 32> {
        array<float, 32> block {};
        block[usize()] = dc;
        for (unsigned i = 1; i < width * 4; ++i)
            block[usize(i)] = coeff[usize(start + i / width * 16 + i % width * (8 / width))];
        return block;
    }

    void quadrants(slice<float> coeff, mut_ref<float[]> out, bool identity) const {
        const auto dc = expand(coeff[usize()], coeff[usize(1)], coeff[usize(8)], coeff[usize(9)]);
        for (unsigned i = 0; i < 4; ++i) {
            const auto start = (i / 2) * 8 + i % 2;
            auto       block = gather(coeff, start, 4, dc[usize(i)]);
            if (! identity) {
                inverse(4, 4, block.as_mut_slice(), out, 4 * start, 8);
                continue;
            }
            // Identity residuals reference pixel (1,1), whose slot holds the corner residual.
            float sum = 0;
            for (unsigned k = 1; k < 16; ++k) sum += block[usize(k)];
            const auto anchor = dc[usize(i)] - sum / 16;
            block[usize()]    = block[usize(5)];
            block[usize(5)]   = 0;
            for (unsigned k = 0; k < 16; ++k)
                out[usize(4 * start + (k / 4) * 8 + k % 4)] = block[usize(k)] + anchor;
        }
    }

    void halves(slice<float> coeff, mut_ref<float[]> out, bool vertical) const {
        const auto mean = coeff[usize()], diff = coeff[usize(8)];
        for (unsigned i = 0; i < 2; ++i) {
            auto block = gather(coeff, i * 8, 8, i ? mean - diff : mean + diff);
            inverse(vertical ? 4 : 8,
                    vertical ? 8 : 4,
                    block.as_mut_slice(),
                    out,
                    i * (vertical ? 4 : 32),
                    8);
        }
    }

    static void corner(slice<float> data, mut_ref<float[]> out, unsigned flip_x, unsigned flip_y) {
        // ISO/IEC 18181-1 AFV basis, lower triangles. Six vectors are antisymmetric.
        using Triangle = array<float, 10>;
        static constexpr array<Triangle, 15> basis {
            Triangle { 0.876902938f,
                       0.220651805f,
                       -0.101400502f,
                       -0.101400502f,
                       -0.101400502f,
                       -0.101400502f,
                       -0.101400502f,
                       -0.101400502f,
                       -0.101400502f,
                       -0.101400502f },
            Triangle { 0.0f,
                       0.0f,
                       0.0f,
                       -0.40670076f,
                       -0.195743993f,
                       0.0f,
                       -0.444448173f,
                       -0.29291001f,
                       -0.113790743f,
                       0.0f },
            Triangle { 0.0f,
                       0.0f,
                       0.470670223f,
                       -0.21255748f,
                       -0.162120521f,
                       -0.470670223f,
                       0.308549702f,
                       0.0f,
                       -0.146429181f,
                       0.425114959f },
            Triangle { 0.0f, 0.707106769f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f },
            Triangle { -0.41053775f,
                       0.623548508f,
                       -0.0643507168f,
                       -0.0643507168f,
                       -0.0643507168f,
                       -0.0643507168f,
                       -0.0643507168f,
                       -0.0643507168f,
                       -0.0643507168f,
                       -0.0643507168f },
            Triangle { 0.0f,
                       0.0f,
                       -0.0403851531f,
                       -0.451755673f,
                       0.00741822645f,
                       0.11074166f,
                       0.158545032f,
                       0.393510342f,
                       0.0829816312f,
                       -0.451755673f },
            Triangle { 0.0f,
                       0.0f,
                       0.0f,
                       0.304684758f,
                       0.290480137f,
                       0.0f,
                       -0.511261642f,
                       0.0657870173f,
                       0.238897741f,
                       0.0f },
            Triangle { 0.0f,
                       0.0f,
                       0.162723407f,
                       0.301792949f,
                       0.0952002257f,
                       -0.162723407f,
                       0.257923633f,
                       0.0f,
                       -0.353123844f,
                       -0.603585899f },
            Triangle { 0.0f,
                       0.0f,
                       0.0f,
                       -0.408248305f,
                       0.0f,
                       0.0f,
                       0.0f,
                       0.408248305f,
                       0.408248305f,
                       0.0f },
            Triangle { 0.0f,
                       0.0f,
                       0.0f,
                       -0.174786702f,
                       0.367539793f,
                       0.0f,
                       -0.0812611207f,
                       0.30788222f,
                       -0.482668906f,
                       0.0f },
            Triangle { 0.0f,
                       0.0f,
                       0.0f,
                       0.211056009f,
                       -0.492158592f,
                       0.0f,
                       -0.185671806f,
                       0.385250151f,
                       -0.174194127f,
                       0.0f },
            Triangle { 0.0f,
                       0.0f,
                       0.736749768f,
                       -0.142660841f,
                       0.246271074f,
                       0.14883399f,
                       -0.341644675f,
                       -0.0857401937f,
                       -0.0476868041f,
                       -0.142660841f },
            Triangle { 0.0f,
                       0.0f,
                       0.0875511467f,
                       -0.138135403f,
                       -0.0794670656f,
                       0.497246474f,
                       0.330228269f,
                       -0.461337477f,
                       0.125380591f,
                       -0.138135403f },
            Triangle { 0.0f,
                       0.0f,
                       -0.292102665f,
                       -0.174376026f,
                       0.362381727f,
                       0.292102665f,
                       0.0702790692f,
                       0.0f,
                       -0.432660788f,
                       0.348752052f },
            Triangle { 0.0f,
                       0.0f,
                       0.194028929f,
                       0.113549873f,
                       -0.435190499f,
                       0.555044353f,
                       -0.0741750449f,
                       0.219186842f,
                       -0.254682779f,
                       0.113549873f }
        };
        constexpr auto antisymmetric = (1u << 2) | (1u << 4) | (1u << 7) | (7u << 9);
        for (unsigned y = 0; y < 4; ++y) {
            for (unsigned x = 0; x < 4; ++x) {
                const auto offset = y >= x ? y * (y + 1) / 2 + x : x * (x + 1) / 2 + y;
                float      value  = data[usize()];
                for (unsigned i = 1; i < 16; ++i) {
                    auto weight = basis[usize(i - 1)][usize(offset)];
                    if (x > y && ((antisymmetric >> i) & 1)) weight = -weight;
                    value = madd(weight, data[usize(i)], value);
                }
                out[usize((y ^ flip_y) * 8 + (x ^ flip_x))] = value;
            }
        }
    }

    void afv(unsigned orientation, slice<float> coeff, mut_ref<float[]> out) const {
        const auto right = (orientation & 1) != 0, bottom = orientation >= 2;
        const auto upper   = coeff[usize()] + coeff[usize(8)];
        auto       special = gather(coeff, 0, 4, upper + coeff[usize(1)]);
        corner(special.as_slice(), out, right ? 7 : 0, bottom ? 7 : 0);
        auto square = gather(coeff, 1, 4, upper - coeff[usize(1)]);
        inverse(4, 4, square.as_mut_slice(), out, (bottom ? 32 : 0) + (right ? 0 : 4), 8);
        auto half = gather(coeff, 8, 8, coeff[usize()] - coeff[usize(8)]);
        inverse(8, 4, half.as_mut_slice(), out, bottom ? 0 : 32, 8);
    }

public:
    static auto make(unsigned used_strategies, Workspace&) -> JxlResult<DctTransform> {
        if (used_strategies >> Strategy::count) return Err(Error::InvalidData());
        DctTransform result;
        result.strategies_ = used_strategies;
        unsigned maximum   = 1;
        for (unsigned i = 0; i < Strategy::count; ++i) {
            if (! (used_strategies & (1u << i))) continue;
            const Strategy s { i };
            maximum = rstd::cmp::max(maximum, rstd::cmp::max(s.width(), s.height()));
        }
        constexpr auto pi = f64::consts::PI.to_primitive();
        for (unsigned n = 4; n <= maximum * 8; n *= 2) {
            for (unsigned i = 0; i < n / 2; ++i) {
                const auto angle = pi * (i + 0.5) / n;
                result.rotations_[usize(n / 2 + i)] =
                    static_cast<float>(0.5 / f64(angle).cos().to_primitive());
            }
        }
        // Compensate the three successive 2x averages that produce the DC grid.
        for (unsigned n = 1; n <= maximum; n *= 2) {
            for (unsigned i = 0; i < n; ++i) {
                const auto angle = f64(pi * i / (16 * n));
                const auto attenuation =
                    angle.cos() * (angle * f64(2)).cos() * (angle * f64(4)).cos();
                result.resampling_[usize(n + i)] =
                    static_cast<float>(1.0 / attenuation.to_primitive());
            }
        }
        return Ok(rstd::move(result));
    }

    // DCT8 and DCT16 use the first 1 or 4 zigzag slots for spatial DC samples.
    void forward_square(unsigned side, mut_ref<float[]> pixels, mut_ref<float[]> out) const {
        lines<true>(
            side,
            side,
            [&](unsigned x, unsigned y) {
                return pixels[usize(y * side + x)];
            },
            [&](unsigned x, unsigned y, float value) {
                pixels[usize(y * side + x)] = value;
            });
        lines<true>(
            side,
            side,
            [&](unsigned y, unsigned x) {
                return pixels[usize(y * side + x)];
            },
            [&](unsigned y, unsigned x, float value) {
                out[index(side, side, x, y)] = value;
            });
        if (side == 16) {
            const auto f  = resampling_[usize(3)];
            const auto dc = expand(
                out[usize()], out[usize(1)] / f, out[usize(16)] / f, out[usize(17)] / (f * f));
            for (unsigned i = 0; i < 4; ++i) out[usize((i / 2) * 16 + i % 2)] = dc[usize(i)];
        }
    }

    auto transform(Strategy         strategy,
                   mut_ref<float[]> coefficients,
                   slice<float>     dc,
                   unsigned         dc_stride,
                   mut_ref<float[]> output) const -> JxlResult<empty> {
        if (strategy.kind >= Strategy::count || ! (strategies_ & (1u << strategy.kind)))
            return Err(Error::InvalidData());
        const auto w = strategy.width(), h = strategy.height();
        const auto size   = usize(strategy.size());
        const auto extent = rstd::uint64_t(h - 1) * dc_stride + w;
        if (dc_stride < w || dc.len().to_primitive() < extent || coefficients.len() < size ||
            output.len() < size)
            return Err(Error::InvalidData());
        restore_low(w, h, dc, dc_stride, coefficients, output);
        switch (strategy.kind) {
        case 1: quadrants(coefficients.as_ref(), output, true); break;
        case 2: pairs(coefficients, output); break;
        case 3: quadrants(coefficients.as_ref(), output, false); break;
        case 12:
        case 13: halves(coefficients.as_ref(), output, strategy.kind == 13); break;
        case 14:
        case 15:
        case 16:
        case 17: afv(strategy.kind - 14, coefficients.as_ref(), output); break;
        default: inverse(8 * w, 8 * h, coefficients, output, 0, 8 * w); break;
        }
        return Ok(empty {});
    }
};
} // namespace lijxl
