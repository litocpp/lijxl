module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :encode_bits;
import :dct;
import :dct_transform;
import :quant;
import :hf;
import :lf;

using namespace rstd::prelude;
namespace lijxl
{
namespace
{
using Tile = array<array<float, 256>, 3>;

struct XybInput {
    Samples           samples;
    bool              gray, linear;
    float             bias;
    array<float, 256> curve {};

    XybInput(licolor::PixelView view, bool linear)
        : samples(Samples::from(view)),
          gray(samples.stride <= 2 * samples.bytes),
          linear(linear),
          bias(f32(Opsin::bias).cbrt().to_primitive()) {
        if (samples.bytes == 1)
            for (unsigned i = 0; i < 256; ++i) curve[usize(i)] = decode(i, 255);
    }
    auto decode(int sample, int peak) const -> float {
        const auto v = f64(static_cast<double>(sample) / peak);
        return static_cast<float>(
            (linear ? v : licolor::TransferCurve::srgb().decode(v)).to_primitive());
    }
    auto component(usize at, unsigned c) const -> float {
        const auto v = samples.read(at, c);
        return samples.bytes == 1 ? curve[usize(v)] : decode(v, 65535);
    }
    void
    load(Tile& tile, unsigned left, unsigned top, unsigned width_out, unsigned height_out) const {
        const auto mirror = [](unsigned p, unsigned n) {
            if (p < n) return p;
            p %= 2 * n;
            return p < n ? p : 2 * n - 1 - p;
        };
        const auto absorb = [&](float light) {
            return f32(light - Opsin::bias).cbrt().to_primitive() + bias;
        };
        const auto width  = samples.view.width.to_primitive(),
                   height = samples.view.height.to_primitive();
        for (unsigned y = 0; y < height_out; ++y)
            for (unsigned x = 0; x < width_out; ++x) {
                const auto  at = samples.offset(mirror(left + x, width), mirror(top + y, height));
                const auto  i  = usize(y * 16 + x);
                const float r  = component(at, 0);
                if (gray) {
                    tile[usize()][i] = tile[usize(2)][i] = 0;
                    tile[usize(1)][i]                    = absorb(r);
                    continue;
                }
                const float g = component(at, 1), b = component(at, 2);
                const auto  l     = absorb(.30f * r + .622f * g + .078f * b);
                const auto  m     = absorb(.23f * r + .692f * g + .078f * b);
                const auto  s     = absorb(.243422689f * r + .204767444f * g + .551809867f * b);
                const auto  lum   = (l + m) * .5f;
                tile[usize()][i]  = (l - m) * .5f;
                tile[usize(1)][i] = lum;
                tile[usize(2)][i] = s - lum;
            }
    }
};

struct Basis {
    array<HFPass::Index, 256> order {};
    array<float, 768>         weights {};

    auto init(Strategy strategy, const VarDctSettings& settings) -> JxlResult<empty> {
        HFPass::natural(strategy, order.as_mut_slice());
        auto           table = QuantTable::preset(strategy.kind);
        const unsigned side  = 8 * strategy.width();
        rstd_try(table.fill(
            side, side, weights.as_mut_slice().subslice(usize(), usize(3 * side * side))));
        const auto x = quant_matrix_multiplier(settings.x_scale);
        const auto b = quant_matrix_multiplier(settings.b_scale);
        for (unsigned i = 0; i < strategy.size(); ++i) {
            weights[usize(i)] *= x;
            weights[usize(2 * strategy.size() + i)] *= b;
        }
        return Ok(empty {});
    }
};

struct Scale {
    unsigned    global, dc;
    float       factor;
    static auto from(float d) -> Scale {
        const auto d_dc = rstd::cmp::max(
            .5f * d, rstd::min(d, .3f * f32(d / .3f).powf(f32(.83f)).to_primitive()));
        const auto global = static_cast<unsigned>(.765f * 65536 / (32 * d) + .5f);
        const auto factor = static_cast<float>(global) / 65536;
        const auto dc     = static_cast<unsigned>(rstd::min(50.f, 1.095924f / d_dc) / factor + .5f);
        return { global, dc, factor };
    }
};

struct Block {
    usize         start {};
    unsigned      side {}, quant {};
    array<int, 3> dc {};
};

auto round_sample(float value) -> int {
    return static_cast<int>(value + (value < 0 ? -.5f : .5f));
}

struct Spectrum {
    unsigned      width, height;
    Buffer<Block> blocks;
    Buffer<int>   ac;
    Buffer<float> cache;
    Scale         scale {};

    auto index(unsigned x, unsigned y) const -> usize { return usize(y) * usize(width) + usize(x); }
    auto group(unsigned i, unsigned dim) const -> BlockRect {
        return BlockRect::group(width, height, i, dim);
    }

    void quantize(unsigned x, unsigned y, slice<float> weighted) {
        const auto& block = blocks[index(x, y)];
        const auto  side = block.side, size = side * side, span = side / 8;
        const auto  strength = scale.factor * block.quant;
        for (unsigned c = 0; c < 3; ++c) {
            const auto start = block.start + usize(c * size);
            for (unsigned k = 0; k < size; ++k) {
                const bool  low = k < span * span;
                const float v =
                    weighted[usize(c * size + k)] * (low ? scale.factor * scale.dc : strength);
                const auto q = round_sample(v);
                if (low)
                    blocks[index(x + k % span, y + k / span)].dc[usize(c)] = q;
                else
                    ac[start + usize(k)] = q;
            }
        }
    }
    void requantize(float d) {
        scale = Scale::from(d);
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                const auto& block = blocks[index(x, y)];
                if (block.side)
                    quantize(
                        x,
                        y,
                        cache.as_slice().subslice(block.start, usize(3 * block.side * block.side)));
            }
    }
};

struct Activity {
    float       mean {}, peak {}, chroma {};
    static auto measure(const Tile& tile, unsigned origin, unsigned side) -> Activity {
        Activity a;
        for (unsigned y = 0; y < side; ++y)
            for (unsigned x = 0; x < side; ++x) {
                const auto i    = usize(origin + y * 16 + x);
                const auto edge = [&](usize j) {
                    const auto delta = [&](usize c) {
                        return f32(tile[c][i] - tile[c][j]).abs().to_primitive();
                    };
                    const float luma = delta(usize(1));
                    a.mean += luma;
                    a.peak   = rstd::cmp::max(a.peak, luma);
                    a.chroma = rstd::cmp::max(a.chroma,
                                              rstd::cmp::max(8 * delta(usize()), delta(usize(2))));
                };
                if (x) edge(i - usize(1));
                if (y) edge(i - usize(16));
            }
        a.mean /= 2 * side * (side - 1);
        return a;
    }

    auto smooth() const -> bool { return peak < .08f && chroma < .05f; }
    auto quant() const -> unsigned {
        // Dense texture masks luma error. Saturated edges amplify chroma error after inverse XYB.
        const auto base = 24 + 12 / (1 + 32 * mean) + rstd::min(6.f, peak * 12);
        const auto gain = rstd::cmp::max(1.f, rstd::min(5.f, .5f + 12 * chroma));
        return static_cast<unsigned>(base * gain);
    }
};

struct TransformChoice {
    array<float, 768>  coefficients;
    array<unsigned, 4> quant;
    unsigned           span;
    float              score {};

    void compute(const DctTransform&   dct,
                 const Basis&          basis,
                 const Tile&           tile,
                 unsigned              nx,
                 unsigned              ny,
                 unsigned              blocks,
                 const VarDctSettings& settings,
                 Scale                 scale) {
        span            = blocks;
        const auto side = 8 * span, size = side * side;
        const bool search = settings.effort == VarDctEffort::Best;
        score             = 0;
        array<float, 256> spatial, transformed;
        for (unsigned dy = 0; dy < ny; dy += span)
            for (unsigned dx = 0; dx < nx; dx += span) {
                const auto origin   = 8 * (dy * 16 + dx);
                const auto slot     = usize(dy * nx + dx);
                quant[slot]         = settings.effort == VarDctEffort::Fast
                                          ? 32
                                          : Activity::measure(tile, origin, side).quant();
                const auto strength = scale.factor * quant[slot];
                for (usize c {}; c < usize(3); ++c) {
                    for (unsigned j = 0; j < side; ++j)
                        for (unsigned i = 0; i < side; ++i)
                            spatial[usize(j * side + i)] = tile[c][usize(origin + j * 16 + i)];
                    dct.forward_square(side, spatial.as_mut_slice(), transformed.as_mut_slice());
                    unsigned end        = span * span;
                    float    distortion = 0;
                    for (unsigned k = 0; k < size; ++k) {
                        const auto i  = usize(basis.order[usize(k)]);
                        const bool dc = k < span * span;
                        const auto q =
                            dc ? Quantization::default_dc[c] : basis.weights[c * usize(size) + i];
                        const auto v = transformed[i] / q;
                        coefficients[slot * usize(192) + c * usize(size) + usize(k)] = v;
                        if (! search || dc) continue;
                        const int value = round_sample(v * strength);
                        if (value) {
                            end = k + 1;
                            score += 1 + symbol_width(packed(value));
                        }
                        const auto bias = Opsin {}.quant_biases;
                        const auto error =
                            transformed[i] -
                            Quantization::adjust(value, bias[c], bias[usize(3)]) * q / strength;
                        distortion += error * error;
                    }
                    if (search) {
                        // Estimate token cost through the last nonzero and spatial error by Parseval.
                        const float weight = c == usize() ? 64.f : c == usize(1) ? 1.f : .25f;
                        score += 2 + end - span * span +
                                 distortion * weight * size * 8000 /
                                     (settings.distance * settings.distance);
                    }
                }
            }
    }

    void store(Spectrum& image, unsigned x, unsigned y, unsigned nx, unsigned ny) const {
        for (unsigned dy = 0; dy < ny; dy += span)
            for (unsigned dx = 0; dx < nx; dx += span) {
                const auto slot   = usize(dy * nx + dx);
                auto&      block  = image.blocks[image.index(x + dx, y + dy)];
                block.side        = 8 * span;
                block.quant       = quant[slot];
                const auto count  = usize(192 * span * span);
                const auto values = coefficients.as_slice().subslice(slot * usize(192), count);
                if (! image.cache.is_empty())
                    for (usize i {}; i < count; ++i) image.cache[block.start + i] = values[i];
                else
                    image.quantize(x + dx, y + dy, values);
            }
    }
};

auto analyze(const RasterInput& input, const VarDctSettings& settings, Workspace& work)
    -> JxlResult<Spectrum> {
    const unsigned w     = (input.width.to_primitive() + 7) / 8,
                   h     = (input.height.to_primitive() + 7) / 8;
    const auto     count = usize(w) * usize(h);
    if (count > usize::MAX / usize(192)) return Err(Error::LimitExceeded());
    Spectrum   image { w,
                       h,
                       rstd_try(work.make<Block>(count)),
                       rstd_try(work.make<int>(count * usize(192))),
                       rstd_try(work.make<float>(settings.target ? count * usize(192) : usize())),
                       Scale::from(settings.distance) };
    const bool fast = settings.effort == VarDctEffort::Fast;
    const auto dct  = rstd_try(DctTransform::make(fast ? 1 : 17, work));
    Basis      small, large;
    rstd_try(small.init(Strategy { 0 }, settings));
    if (! fast) rstd_try(large.init(Strategy { 4 }, settings));
    const XybInput  source(input.pixels, settings.linear);
    Tile            tile;
    TransformChoice selected, alternative;
    usize           start {};
    for (unsigned y = 0; y < h; y += 2)
        for (unsigned x = 0; x < w; x += 2) {
            const auto nx = rstd::min(w - x, 2u), ny = rstd::min(h - y, 2u);
            const bool full = nx == 2 && ny == 2;
            source.load(tile, x * 8, y * 8, nx * 8, ny * 8);
            for (unsigned dy = 0; dy < ny; ++dy)
                for (unsigned dx = 0; dx < nx; ++dx) {
                    image.blocks[image.index(x + dx, y + dy)].start = start;
                    start += usize(192);
                }
            const bool merge = full && ! fast && Activity::measure(tile, 0, 16).smooth();
            selected.compute(
                dct, merge ? large : small, tile, nx, ny, merge ? 2 : 1, settings, image.scale);
            if (full && settings.effort == VarDctEffort::Best) {
                alternative.compute(
                    dct, merge ? small : large, tile, nx, ny, merge ? 1 : 2, settings, image.scale);
                if (alternative.score < selected.score) {
                    alternative.store(image, x, y, nx, ny);
                    continue;
                }
            }
            selected.store(image, x, y, nx, ny);
        }
    return Ok(rstd::move(image));
}

// One gradient leaf for DC, strategy metadata and lossless extra channels.
void write_tree(auto& bits, const Prefix& residual) {
    constexpr array<unsigned, 5> leaf { 0u, 5u, 0u, 0u, 0u };
    Histogram                    counts {};
    for (auto v : leaf) ++counts[usize(symbol_width(v))];
    Prefix tree;
    tree.build(counts.as_slice());
    bits.write(1, 1);
    write_single_code(bits, tree);
    for (auto v : leaf) emit_uint(bits, tree, v);
    write_single_code(bits, residual, false);
}

constexpr unsigned ac_context(unsigned pass) {
    return 1 + 2 * pass;
}

struct Histograms {
    array<Histogram, 7> counts {};
    void                write(unsigned, unsigned) {}
    void                emit(unsigned context, unsigned value) {
        auto& f = counts[usize(context)][usize(symbol_width(value))];
        if (f != ~0u) ++f;
    }
};

struct Codes {
    Prefix           modular;
    array<Prefix, 6> ac;
    array<bool, 3>   split {};

    auto get(unsigned context) const -> const Prefix& {
        return context ? ac[usize(context - 1)] : modular;
    }
    static auto cost(const Prefix& code, slice<unsigned> counts) -> rstd::uint64_t {
        BitCount header;
        write_alphabet(header, code.alphabet);
        code.describe(header);
        if (code.used == 1) return header.bits;
        for (usize i {}; i < counts.len(); ++i)
            header.bits += rstd::uint64_t(counts[i]) * code.lengths[i];
        return header.bits;
    }

    void train(unsigned pass, const Histograms& stats) {
        const auto  id     = usize(ac_context(pass));
        auto&       nz     = ac[id - usize(1)];
        auto&       values = ac[id];
        auto        a      = stats.counts[id];
        const auto& b      = stats.counts[id + usize(1)];
        // A zero-byte final AC section prevents progressive readers from reaching the last pass.
        // Keep a bit for each nonzero count when the only count is zero or one.
        if (! a[usize()] && a[usize(1)])
            a[usize()] = 1;
        else if (a[usize()] && ! a[usize(1)])
            a[usize(1)] = 1;
        Histogram both {};
        bool      any = false;
        for (usize i {}; i < a.len(); ++i) {
            both[i] = a[i] + rstd::min(~0u - a[i], b[i]);
            any |= b[i] != 0;
        }
        Prefix joint;
        joint.build(both.as_slice());
        if (any) {
            nz.build(a.as_slice());
            values.build(b.as_slice());
            const auto overhead =
                BlockContexts::count_buckets + BlockContexts::density_buckets + 24;
            if (cost(nz, a.as_slice()) + cost(values, b.as_slice()) + overhead <
                cost(joint, both.as_slice())) {
                split[usize(pass)] = true;
                return;
            }
        }
        split[usize(pass)] = false;
        nz = values = joint;
    }

    void write_pass(auto& bits, unsigned pass) const {
        const auto& counts = get(ac_context(pass));
        if (! split[usize(pass)]) return write_single_code(bits, counts);
        const auto& values = get(ac_context(pass) + 1);
        bits.write(1, 0);
        bits.write(1, 1);
        bits.write(2, 1);
        for (unsigned i = 0; i < BlockContexts::count_buckets; ++i) bits.write(1, 0);
        for (unsigned i = 0; i < BlockContexts::density_buckets; ++i) bits.write(1, 1);
        bits.write(1, 1);
        bits.write(8, 0);
        write_alphabet(bits, counts.alphabet);
        write_alphabet(bits, values.alphabet);
        counts.describe(bits);
        values.describe(bits);
    }
};

template<class Bits>
struct Symbols {
    Bits&        bits;
    const Codes& codes;

    void write(unsigned width, unsigned value) { bits.write(width, value); }
    void emit(unsigned context, unsigned value) { emit_uint(bits, codes.get(context), value); }
};

void plane(auto& out, unsigned width, unsigned height, auto sample) {
    array<int, 256> previous {};
    for (unsigned y = 0; y < height; ++y) {
        int left = previous[usize()], nw = left;
        for (unsigned x = 0; x < width; ++x) {
            const int top = y ? previous[usize(x)] : left;
            const int v   = sample(x, y);
            out.emit(0, packed(v - clamped_gradient(left, top, nw)));
            previous[usize(x)] = v;
            nw                 = top;
            left               = v;
        }
    }
}

struct Extra {
    Samples  samples;
    unsigned channel, shift;
};

struct Scan {
    array<unsigned, 64>  small {};
    array<unsigned, 256> large {};
    Passes               passes;

    explicit Scan(Passes p): passes(p) {
        if (p.count != 3) return;
        array<HFPass::Index, 256> order;
        for (auto kind : { 0u, 4u }) {
            const Strategy strategy { kind };
            HFPass::natural(strategy, order.as_mut_slice());
            const auto span = strategy.width(), side = 8 * span;
            for (unsigned k = 0; k < strategy.size(); ++k) {
                const unsigned i         = order[usize(k)];
                const auto     frequency = rstd::cmp::max(i / side, i % side) / span;
                (kind ? large[usize(k)] : small[usize(k)]) = frequency < 2   ? 0
                                                             : frequency < 3 ? 1
                                                                             : 2;
            }
        }
    }

    auto value(unsigned pass, unsigned size, unsigned k, int coefficient) const -> int {
        if (passes.count == 1) return coefficient;
        if (passes.count == 2) return pass ? coefficient % 2 : coefficient / 2;
        const auto which = size == 64 ? small[usize(k)] : large[usize(k)];
        return which == pass ? coefficient : 0;
    }
};

struct Payload {
    const RasterInput&    input;
    const VarDctSettings& settings;
    const Spectrum&       image;
    GroupGrid             grid;
    Scan                  scan;
    unsigned              first {};

    Payload(const RasterInput&    input,
            const VarDctSettings& settings,
            const Spectrum&       image,
            GroupGrid             grid)
        : input(input), settings(settings), image(image), grid(grid), scan(grid.passes) {
        while (first < input.extras) {
            const auto view = extra(first).samples.view;
            if (view.width > u32(256) || view.height > u32(256)) break;
            ++first;
        }
    }

    auto extra(unsigned i) const -> Extra {
        if (usize(input.extras) > input.extra.len()) {
            if (! i) {
                const auto s = Samples::from(input.pixels);
                return { s, s.stride / s.bytes - 1, 0 };
            }
            --i;
        }
        return { Samples::from(input.extra[usize(i)]), 0, input.channels[usize(i)].shift };
    }
    void extras(auto& out, bool global, bool dc, unsigned pass, unsigned group) const {
        bool header = global && input.extras;
        if (header) out.write(4, 3);
        for (unsigned i = global ? 0 : first; i < (global ? first : input.extras); ++i) {
            const auto e = extra(i);
            if (! global &&
                (dc != (e.shift >= 3) || (! dc && grid.passes.by_shift[usize(e.shift)] != pass)))
                continue;
            const auto width  = e.samples.view.width.to_primitive(),
                       height = e.samples.view.height.to_primitive();
            const auto dim    = (dc ? 2048 : 256) >> e.shift;
            const auto rect   = global ? BlockRect { 0, 0, width, height }
                                       : BlockRect::group(width, height, group, dim);
            if (! header) {
                out.write(4, 3);
                header = true;
            }
            plane(out, rect.width, rect.height, [&](unsigned x, unsigned y) {
                return e.samples.read(e.samples.offset(rect.left + x, rect.top + y), e.channel);
            });
        }
    }
    void blocks(BlockRect rect, auto visit) const {
        for (unsigned y = 0; y < rect.height; ++y)
            for (unsigned x = 0; x < rect.width; ++x) {
                const auto& block = image.blocks[image.index(rect.left + x, rect.top + y)];
                if (block.side) visit(block);
            }
    }

    void dc_group(auto& out, unsigned group) const {
        const auto rect = image.group(group, 256);
        out.write(2, 0);
        out.write(4, 3);
        for (unsigned c : { 1u, 0u, 2u }) {
            plane(out, rect.width, rect.height, [&](unsigned x, unsigned y) {
                return image.blocks[image.index(rect.left + x, rect.top + y)].dc[usize(c)];
            });
        }
        extras(out, false, true, 0, group);
        unsigned count = 0;
        blocks(rect, [&](const Block&) {
            ++count;
        });
        out.write(symbol_width(rect.width * rect.height - 1), count - 1);
        out.write(4, 3);
        const auto tiles = ((rect.width + 7) / 8) * ((rect.height + 7) / 8);
        for (unsigned i = 0; i < 2 * tiles; ++i) out.emit(0, 0);
        // Two rows of up to 65536 samples. Regenerate the strategy above each quantizer.
        for (unsigned row = 0; row < 2; ++row) {
            int  left = 0, nw = 0;
            bool first_column = true;
            blocks(rect, [&](const Block& block) {
                const int kind = block.side == 16 ? 4 : 0;
                if (row && first_column) left = nw = kind;
                const auto top   = row ? kind : left;
                const int  value = row ? static_cast<int>(block.quant) - 1 : kind;
                out.emit(0, packed(value - clamped_gradient(left, top, nw)));
                first_column = false;
                nw           = top;
                left         = value;
            });
        }
        out.emit(0, packed(settings.epf_iters ? 4 : 0));
        for (unsigned i = 1; i < rect.width * rect.height; ++i) out.emit(0, 0);
    }

    void ac_group(auto& out, unsigned pass, unsigned group) const {
        blocks(image.group(group, 32), [&](const Block& block) {
            const auto size = block.side * block.side, covered = size / 64;
            for (unsigned c : { 1u, 0u, 2u }) {
                const auto      base  = block.start + usize(c * size);
                unsigned        count = 0, end = 0;
                array<int, 256> values;
                for (unsigned k = covered; k < size; ++k) {
                    const int v      = scan.value(pass, size, k, image.ac[base + usize(k)]);
                    values[usize(k)] = v;
                    if (v) {
                        ++count;
                        end = k + 1;
                    }
                }
                out.emit(ac_context(pass), count);
                for (unsigned k = covered; k < end; ++k)
                    out.emit(ac_context(pass) + 1, packed(values[usize(k)]));
            }
        });
        extras(out, false, false, pass, group);
    }

    void low_header(auto& out) const {
        if constexpr (requires { out.codes; }) {
            auto& bits = out.bits;
            if (settings.has_noise())
                for (auto n : settings.noise) bits.write(10, n);
            bits.write(1, 1);
            write_field(bits, Quantization::global_fields, image.scale.global).unwrap();
            write_field(bits, Quantization::dc_fields, image.scale.dc).unwrap();
            const bool custom =
                out.codes.split[usize()] || out.codes.split[usize(1)] || out.codes.split[usize(2)];
            bits.write(1, ! custom);
            if (custom) {
                bits.write(16, 0); // One block context for all channels and quantizers.
                bits.write(1, 1);
                bits.write(2, 0);
            }
            bits.write(1, 1);
            write_tree(bits, out.codes.modular);
        }
        extras(out, true, false, 0, 0);
    }
    void high_header(Histograms&) const {}
    void high_header(auto& out) const {
        auto& bits = out.bits;
        bits.write(1, 1);
        bits.write(symbol_width(grid.groups_x * grid.groups_y - 1), 0);
        for (unsigned i = 0; i < grid.passes.count; ++i) {
            bits.write(2, 2);
            out.codes.write_pass(bits, i);
        }
    }
    void section(auto& out, unsigned id) const {
        const auto first_group = grid.first_group();
        if (! id) low_header(out);
        if (! first_group || (id && id <= grid.dc_groups)) dc_group(out, id ? id - 1 : 0);
        if (! first_group || id + 1 == first_group) high_header(out);
        if (id >= first_group) {
            const auto groups = grid.groups_x * grid.groups_y;
            ac_group(out, (id - first_group) / groups, (id - first_group) % groups);
        }
    }

    auto measure(Codes& codes, mut_ref<unsigned[]> sizes) const -> JxlResult<rstd::uint64_t> {
        Histograms stats;
        for (unsigned i = 0; i < grid.section_count(); ++i) section(stats, i);
        codes.modular.build(stats.counts[usize()].as_slice());
        for (unsigned i = 0; i < grid.passes.count; ++i) codes.train(i, stats);
        BitCount       toc;
        rstd::uint64_t bytes = 0;
        for (unsigned i = 0; i < grid.section_count(); ++i) {
            BitCount          bits;
            Symbols<BitCount> stream { bits, codes };
            section(stream, i);
            bits.align();
            if (bits.bits / 8 > (1u << 30)) return Err(Error::LimitExceeded());
            const auto size = static_cast<unsigned>(bits.bits / 8);
            sizes[usize(i)] = size;
            rstd_try(write_field(toc, section_fields, size));
            bytes += size;
        }
        toc.align();
        return Ok(bytes + toc.bits / 8);
    }

    void write(BitWriter& bits, const Codes& codes, slice<unsigned> sizes) const {
        for (auto size : sizes) write_field(bits, section_fields, size).unwrap();
        bits.align();
        Symbols<BitWriter> stream { bits, codes };
        for (unsigned i = 0; i < grid.section_count(); ++i) {
            section(stream, i);
            bits.align();
        }
    }
};
} // namespace

auto encode_vardct(const RasterInput&    input,
                   const VarDctSettings& settings,
                   usize                 limit,
                   Workspace&            work,
                   SharedAllocator       allocator,
                   FilePrefix            prefix,
                   usize&                offset) -> JxlResult<EncodedImage> {
    const auto grid =
        rstd_try(GroupGrid::make({ input.width, input.height }, 256, settings.passes));
    if (usize(grid.section_count()) > limit) return Err(Error::LimitExceeded());
    auto          sizes = rstd_try(work.make<unsigned>(usize(grid.section_count())));
    auto          image = rstd_try(analyze(input, settings, work));
    const Payload payload(input, settings, image, grid);
    Codes         codes;
    if (settings.target) {
        const auto head = prefix.metadata.len() + prefix.first_header.len();
        float      lo = .05f, hi = 25.f;
        bool       fit = false;
        for (unsigned i = 0; i < 10; ++i) {
            const auto d = i == 0 ? hi : i == 1 ? lo : f32(lo * hi).sqrt().to_primitive();
            image.requantize(d);
            const auto bytes = rstd_try(payload.measure(codes, sizes.deref_mut()));
            if (bytes <= limit.to_primitive() &&
                prefix.size(head + usize(bytes), head + limit).is_ok()) {
                hi  = d;
                fit = true;
                if (hi == lo) break;
            } else {
                if (! fit) return Err(Error::LimitExceeded());
                lo = d;
            }
        }
        image.requantize(hi);
    }
    const auto bytes  = rstd_try(payload.measure(codes, sizes.deref_mut()));
    auto       writer = rstd_try(frame_writer(bytes, limit, rstd::move(allocator), prefix, offset));
    payload.write(writer, codes, sizes.as_slice());
    return Ok(rstd::move(writer.bytes));
}
} // namespace lijxl
