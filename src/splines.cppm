module;
#include <rstd/macro.hpp>
module lijxl:splines;
import lijxl;
import :common;
import :entropy;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
using Point = SplinePoint;

auto valid_position(Wide n) noexcept -> bool {
    constexpr int limit = 1 << 23;
    return n > -limit && n < limit;
}

auto read_curve(Spline&        spline,
                Bits&          bits,
                EntropyReader& symbols,
                unsigned&      remaining,
                float          scale,
                Workspace&     work) -> JxlResult<empty> {
    const auto count = rstd_try(symbols.read(bits, 3));
    if (count > remaining) return Err(Error::InvalidData());
    remaining -= count;
    auto points     = rstd_try(work.make<Point>(usize(count + 1)));
    points[usize()] = spline.start;
    Wide x = static_cast<Wide>(spline.start.x), y = static_cast<Wide>(spline.start.y);
    Wide dx = 0, dy = 0;
    for (unsigned i = 1; i <= count; ++i) {
        dx += unpack_residual(rstd_try(symbols.read(bits, 4)));
        dy += unpack_residual(rstd_try(symbols.read(bits, 4)));
        if ((! dx && ! dy) || ! valid_position(dx) || ! valid_position(dy))
            return Err(Error::InvalidData());
        x += dx;
        y += dy;
        if (! valid_position(x) || ! valid_position(y)) return Err(Error::InvalidData());
        points[usize(i)] = Point { static_cast<float>(x), static_cast<float>(y) };
    }
    spline.points = rstd::move(points);
    constexpr array<float, 4> weights { 0.0042f, 0.075f, 0.07f, 0.3333f };
    for (usize c {}; c < weights.len(); ++c) {
        auto& coefficients = spline.dct[c];
        for (usize i {}; i < coefficients.len(); ++i) {
            const auto value = unpack_residual(rstd_try(symbols.read(bits, 5)));
            if (value == -2147483647 - 1) return Err(Error::InvalidData());
            const auto normalization = i == usize() ? 0.7071067811865475f : 1.0f;
            coefficients[i] = static_cast<float>(value) * normalization * weights[c] * scale;
        }
    }
    return Ok(empty {});
}

auto lerp(Point a, Point b, float fraction) -> Point {
    return { a.x + fraction * (b.x - a.x), a.y + fraction * (b.y - a.y) };
}

struct Sample {
    Point point;
    float weight;
};

struct Path {
    Buffer<Sample> samples;
    Point          previous {};
    float          distance {};
    unsigned&      budget;
    Workspace&     work;

    auto emit(Point point, float weight) -> JxlResult<empty> {
        if (budget < 32) return Err(Error::LimitExceeded());
        budget -= 32;
        if (samples.len() == samples.capacity()) rstd_try(work.grow(samples, samples.len()));
        samples.push(Sample { point, weight });
        return Ok(empty {});
    }

    auto advance(Point next) -> JxlResult<empty> {
        for (;;) {
            const auto dx = next.x - previous.x, dy = next.y - previous.y;
            const auto length = f32(dx * dx + dy * dy).sqrt().to_primitive();
            if (distance + length < 1.0f) {
                previous = next;
                distance += length;
                return Ok(empty {});
            }
            const auto point = lerp(previous, next, (1.0f - distance) / length);
            if (distance == 0 && point.x == previous.x && point.y == previous.y)
                return Err(Error::InvalidData());
            rstd_try(emit(point, 1));
            previous = point;
            distance = 0;
        }
    }

    auto sample(slice<Point> points) -> JxlResult<empty> {
        samples.clear();
        previous = points[usize()];
        distance = 0;
        rstd_try(emit(previous, 1));
        for (usize i {}; i + usize(1) < points.len(); ++i) {
            const auto start = points[i], end = points[i + usize(1)];
            const auto left = i == usize() ? lerp(start, end, -1) : points[i - usize(1)];
            const auto right =
                i + usize(2) == points.len() ? lerp(end, start, -1) : points[i + usize(2)];
            const auto knot = [](Point a, Point b) {
                return f32(a.x - b.x).hypot(f32(a.y - b.y)).sqrt().to_primitive();
            };
            const auto u = knot(left, start), v = knot(start, end), w = knot(end, right);
            if (! (u > 0 && v > 0 && w > 0)) return Err(Error::InvalidData());
            // Centripetal Catmull-Rom knots. Keep only the samples spaced one pixel apart.
            for (unsigned k = 1; k < 16; ++k) {
                const auto t = u + (static_cast<float>(k) / 16) * v;
                const auto a = lerp(left, start, t / u);
                const auto b = lerp(start, end, (t - u) / v);
                const auto c = lerp(end, right, (t - (u + v)) / w);
                const auto p = lerp(a, b, t / (u + v)), q = lerp(b, c, (t - u) / (v + w));
                rstd_try(advance(lerp(p, q, (t - u) / v)));
            }
            rstd_try(advance(end));
        }
        return emit(previous, distance);
    }
};

// Match the interpolation and coverage approximations used by libjxl.
auto spline_cos(float angle) -> float {
    constexpr float pi       = f32::consts::PI.to_primitive();
    const auto      turns    = f32(angle * (0.5f / pi)).floor().to_primitive();
    const auto      x        = angle - turns * (2 * pi);
    const auto      half     = rstd::min(x, 2 * pi - x);
    const bool      negative = half >= pi / 2;
    const auto      quarter  = (negative ? pi - half : half) * 0.25f;
    const auto      s        = quarter * quarter;
    const auto      v        = madd(s * s, 0.06960438f, madd(s, -0.84087373f, 1.68179268f));
    const auto      u        = madd(v, v, -1.414213562f);
    const auto      result   = madd(u, u, -1.0f);
    return negative ? -result : result;
}

auto spline_erf(float x) -> float {
    const auto t      = f32(x).abs().to_primitive();
    auto       p      = madd(0.0777394369f, t, 0.000205260015f);
    p                 = madd(p, t, 0.232120216f);
    p                 = madd(p, t, 0.277820801f);
    p                 = madd(p, t, 1.0f);
    const auto r      = 1.0f / (p * p);
    const auto result = madd(-r, r, 1.0f);
    return x < 0 ? -result : result;
}

auto evaluate(const Spline& spline, float progress) -> array<float, 4> {
    constexpr auto  step   = f32::consts::PI.to_primitive() / 32;
    const auto      offset = 31 * progress + 0.5f;
    array<float, 4> values {};
    for (unsigned i = 0; i < 32; ++i) {
        const auto cosine = spline_cos((step * static_cast<float>(i)) * offset);
        for (usize c {}; c < values.len(); ++c)
            values[c] = madd(1.414213562f, cosine * spline.dct[c][usize(i)], values[c]);
    }
    return values;
}

auto draw(Surface& image, const Sample& sample, const array<float, 4>& value, unsigned& budget)
    -> JxlResult<empty> {
    const auto sigma = value[usize(3)];
    if (sample.weight == 0 || sigma == 0 || ! f32(1.0f / sigma).is_finite()) return Ok(empty {});
    float peak = 0.01f;
    for (usize c {}; c < usize(3); ++c)
        peak = rstd::cmp::max(peak, f32(value[c] * sample.weight).abs().to_primitive());
    const auto radius = f32(-2.0f * sigma * sigma * (-6.907755279f - f32(peak).ln().to_primitive()))
                            .sqrt()
                            .to_primitive();
    if (! f32(radius).is_finite()) return Err(Error::LimitExceeded());
    const auto clip = [](float v, unsigned limit, bool last) {
        const auto bound = f32(v).round() + f32(last ? 1.0f : 0.0f);
        return rstd::min(bound.max(f32(0)).as_cast<u32>().to_primitive(), limit);
    };
    const auto point  = sample.point;
    const auto left   = clip(point.x - radius, image.width, false);
    const auto right  = clip(point.x + radius, image.width, true);
    const auto top    = clip(point.y - radius, image.height, false);
    const auto bottom = clip(point.y + radius, image.height, true);
    if (left >= right || top >= bottom) return Ok(empty {});
    if (right - left > budget / (bottom - top)) return Err(Error::LimitExceeded());
    budget -= (right - left) * (bottom - top);
    const auto intensity = 0.25f * sigma * sample.weight;
    const auto inverse   = 1.0f / sigma;
    for (unsigned y = top; y < bottom; ++y) {
        const auto dy  = static_cast<float>(y) - point.y;
        auto       pos = usize(y) * usize(image.width) + usize(left);
        for (unsigned x = left; x < right; ++x) {
            const auto dx       = static_cast<float>(x) - point.x;
            const auto distance = f32(madd(dx, dx, dy * dy)).sqrt().to_primitive();
            const auto delta    = spline_erf(madd(distance, 0.5f, 0.353553391f) * inverse) -
                                  spline_erf(madd(distance, 0.5f, -0.353553391f) * inverse);
            const auto weight   = intensity * (delta * delta);
            auto&      pixel    = image.colors[pos++];
            for (usize c {}; c < usize(3); ++c) pixel[c] = madd(value[c], weight, pixel[c]);
        }
    }
    return Ok(empty {});
}
} // namespace

auto read_splines(Bits& bits, const Frame& frame, FrameTarget& target, Workspace& work)
    -> JxlResult<empty> {
    const auto& header = frame.metadata.header;
    const auto  area =
        rstd::uint64_t(header.coded_width().to_primitive()) * header.coded_height().to_primitive();
    unsigned remaining = static_cast<unsigned>(rstd::cmp::min(area / 2, rstd::uint64_t(1 << 20)));
    auto     code      = rstd_try(EntropyCode::read(bits, 6, work));
    auto     symbols =
        rstd_try(EntropyReader::begin(bits, code, work, usize(remaining) * usize(131) + usize(2)));
    const auto count = rstd_try(symbols.read(bits, 2));
    if (count >= remaining) return Err(Error::InvalidData());
    remaining -= count + 1;
    target.splines  = rstd_try(work.make<Spline>(usize(count + 1)));
    target.spline_x = 0;
    target.spline_b = 1;
    Wide x = 0, y = 0;
    bool first = true;
    for (auto& spline : target.splines) {
        const auto dx = rstd_try(symbols.read(bits, 1));
        const auto dy = rstd_try(symbols.read(bits, 1));
        x += first ? Wide(dx) : Wide(unpack_residual(dx));
        y += first ? Wide(dy) : Wide(unpack_residual(dy));
        if (! valid_position(x) || ! valid_position(y)) return Err(Error::InvalidData());
        spline.start = Point { static_cast<float>(x), static_cast<float>(y) };
        first        = false;
    }
    const auto adjustment =
        static_cast<float>(unpack_residual(rstd_try(symbols.read(bits, 0)))) * 0.125f;
    const auto scale = adjustment < 0 ? 1.0f - adjustment : 1.0f / (1.0f + adjustment);
    for (auto& spline : target.splines)
        rstd_try(read_curve(spline, bits, symbols, remaining, scale, work));
    return symbols.finish();
}

auto apply_splines(Surface& image, FrameTarget& target, Workspace& work) -> JxlResult<empty> {
    // Charge both the 32-term series and the actual clipped footprint for each sample.
    auto budget = static_cast<unsigned>(
        rstd::cmp::min(rstd::uint64_t(1u << 30),
                       (rstd::uint64_t(1u << 25) + 8 * image.colors.len().to_primitive())));
    Path path { rstd_try(work.reserve<Sample>(usize(64))), {}, 0, budget, work };
    for (auto& spline : target.splines) {
        if (spline.points.len() < usize(2)) continue;
        for (usize i {}; i < usize(32); ++i) {
            const auto y = spline.dct[usize(1)][i];
            spline.dct[usize()][i] += target.spline_x * y;
            spline.dct[usize(2)][i] += target.spline_b * y;
        }
        rstd_try(path.sample(spline.points.as_slice()));
        const auto length =
            static_cast<float>(path.samples.len().to_primitive() - 2) + path.distance;
        if (length <= 0) continue;
        const auto inverse = 1.0f / length;
        unsigned   index   = 0;
        for (const auto& sample : path.samples) {
            const auto progress = rstd::min(1.0f, static_cast<float>(index++) * inverse);
            rstd_try(draw(image, sample, evaluate(spline, progress), budget));
        }
    }
    target.splines = {};
    return Ok(empty {});
}
} // namespace lijxl
