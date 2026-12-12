module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :encode_bits;
import :predict;
using namespace rstd::prelude;
namespace lijxl
{
namespace
{
constexpr unsigned tile_dim     = 256;
constexpr unsigned run_symbol   = 33;
constexpr unsigned max_contexts = 4;
using Format                    = licolor::PixelFormat;
struct Samples {
    licolor::PixelView view;
    unsigned           stride, bytes;
    bool               inverted;

    static auto from(licolor::PixelView v) -> Samples {
        const auto l = licolor::pixel_layout(v.format);
        return { v,
                 static_cast<unsigned>(licolor::pixel_bytes(v.format).to_primitive()),
                 static_cast<unsigned>(l.bytes_per_sample.to_primitive()),
                 v.format == Format::Cmyk8 || v.format == Format::Cmyk16 };
    }
    auto offset(unsigned x, unsigned y) const -> usize {
        return usize(y) * view.stride + usize(x) * usize(stride);
    }
    auto read(usize at, unsigned c) const -> int {
        const auto p = at + usize(c * bytes);
        int        v = view.bytes[p].to_primitive();
        if (bytes == 2) v = v * 256 + view.bytes[p + usize(1)].to_primitive();
        return inverted ? (bytes == 1 ? 255 : 65535) - v : v;
    }
    auto rgb(usize at, unsigned transform) const -> array<int, 3> {
        const int r = read(at, 0), g = read(at, 1), b = read(at, 2);
        if (transform == 10) return { g, b - g, r - g };
        if (transform == 6) {
            const int co = r - b, mid = b + (co >> 1), cg = g - mid;
            return { mid + (cg >> 1), co, cg };
        }
        return { r, g, b };
    }
};

struct ColorTable {
    array<unsigned, 256> colors {};
    array<unsigned, 512> slots {};
    unsigned             count {}, components {};
    auto                 key(const Samples& image, usize p) const -> unsigned {
        unsigned v = 0;
        for (unsigned c = 0; c < components; ++c) v |= unsigned(image.read(p, c)) << (8 * c);
        return v;
    }
    auto lookup(unsigned key) const -> unsigned {
        auto i = ((key ^ (key >> 16)) * 2654435769u) >> 23;
        while (slots[usize(i)] && colors[usize(slots[usize(i)] - 1)] != key) i = (i + 1) & 511;
        return i;
    }
    auto build(const Samples& image, unsigned max_colors) -> bool {
        components = image.stride;
        for (unsigned y = 0; y < image.view.height.to_primitive(); ++y) {
            auto p = image.offset(0, y);
            for (unsigned x = 0; x < image.view.width.to_primitive();
                 ++x, p += usize(image.stride)) {
                const auto v   = key(image, p);
                auto&      pos = slots[usize(lookup(v))];
                if (! pos) {
                    if (count == max_colors) return false;
                    colors[usize(count)] = v;
                    pos                  = ++count;
                }
            }
        }
        return true;
    }
    auto index(const Samples& image, usize p) const -> int {
        return static_cast<int>(slots[usize(lookup(key(image, p)))]) - 1;
    }
};

struct Strategy {
    unsigned                      transform {}, contexts { 1 };
    array<int, max_contexts>      bias {};
    array<unsigned, max_contexts> predictor { 5u, 5u, 5u, 5u };
    ColorTable                    table {};
    bool                          palette {}, runs {};
};

struct Scores {
    static constexpr array<unsigned, 7> methods { 5u, 0u, 1u, 2u, 0u, 3u, 4u };
    array<unsigned, 7>                  costs {};
    void add(int sample, int left, int top, int nw, unsigned n, int center) {
        const Neighbors p { left, top, nw, top, left, top, top };
        for (unsigned i = 0; i < n; ++i) {
            const int prediction =
                i == 4 ? center : static_cast<int>(p.predict(methods[usize(i)], 0));
            costs[usize(i)] += symbol_width(packed(sample - prediction));
        }
    }
    auto best(unsigned& predictor, int& bias, unsigned n, int center) const -> unsigned {
        unsigned i = 0;
        for (unsigned j = 1; j < n; ++j)
            if (costs[usize(j)] < costs[usize(i)]) i = j;
        predictor = methods[usize(i)];
        bias      = i == 4 ? center : 0;
        return costs[usize(i)];
    }
};

auto select_strategy(const RasterInput& input, LosslessEffort effort) -> Strategy {
    Strategy strategy;
    if (input.components) {
        strategy.contexts = rstd::min(input.components, max_contexts);
        strategy.runs     = effort != LosslessEffort::Fast;
        return strategy;
    }
    if (effort == LosslessEffort::Fast) return strategy;
    const auto image = Samples::from(input.pixels);
    const auto w = image.view.width.to_primitive(), h = image.view.height.to_primitive();
    const auto channels = image.stride / image.bytes;
    const bool best     = effort == LosslessEffort::Best;
    const auto area     = rstd::uint64_t(w) * h;
    strategy.runs = best || image.bytes == 2 || channels + input.extra.len().to_primitive() == 1;
    if (area < 64) return strategy;
    if (channels >= 3 && image.bytes == 1 && ! image.inverted && input.extra.is_empty() &&
        area >= 1024 && strategy.table.build(image, best ? 256 : 64)) {
        strategy.palette = true;
        strategy.runs    = true;
        return strategy;
    }
    strategy.contexts = rstd::min(channels, max_contexts);
    for (auto c : input.channels)
        if (c.shift) strategy.contexts = 1;
    const auto                   colors          = channels >= 3 ? 3u : 1u;
    const auto                   predictors      = best ? 7u : 5u;
    const auto                   transformations = colors == 1 ? 1u : best ? 3u : 2u;
    constexpr array<unsigned, 3> types { 0u, 10u, 6u };
    const auto                   center = [&](unsigned t, unsigned c) {
        return t && c ? 0 : image.bytes == 1 ? 128 : 32768;
    };
    array<array<Scores, 3>, 3> scores {};
    const unsigned             step_x = 1 + (w - 1) / (best ? 128 : 48);
    const unsigned             step_y = 1 + (h - 1) / (best ? 96 : 48);
    for (unsigned y = step_y / 2; y < h; y += step_y) {
        for (unsigned x = step_x / 2; x < w; x += step_x) {
            const auto at = image.offset(x, y);
            const auto up = y % tile_dim ? at - image.view.stride : at;
            const auto dx = usize(x % tile_dim ? image.stride : 0);
            for (unsigned t = 0; t < transformations; ++t) {
                auto get = [&](usize p) -> array<int, 3> {
                    if (colors == 1) return { image.read(p, 0), 0, 0 };
                    return image.rgb(p, types[usize(t)]);
                };
                const auto s = get(at), l = get(at - dx), u = get(up), nw = get(up - dx);
                for (unsigned c = 0; c < colors; ++c) {
                    const auto i    = usize(c);
                    const int  left = dx != usize() ? l[i] : up != at ? u[i] : 0;
                    const int  top  = up != at ? u[i] : left;
                    scores[usize(t)][i].add(s[i],
                                            left,
                                            top,
                                            dx != usize() && up != at ? nw[i] : left,
                                            predictors,
                                            center(t, c));
                }
            }
        }
    }
    unsigned best_cost = ~0u;
    for (unsigned t = 0; t < transformations; ++t) {
        auto                     methods = strategy.predictor;
        array<int, max_contexts> bias {};
        unsigned                 cost = 0;
        for (unsigned c = 0; c < colors; ++c)
            cost += scores[usize(t)][usize(c)].best(
                methods[usize(c)], bias[usize(c)], predictors, center(t, c));
        if (cost < best_cost) {
            best_cost          = cost;
            strategy.transform = types[usize(t)];
            strategy.predictor = methods;
            strategy.bias      = bias;
        }
    }
    return strategy;
}

struct Stats {
    array<Histogram, max_contexts> frequencies {};
    void                           add(unsigned c, unsigned value, unsigned base) {
        ++frequencies[usize(c)][usize(base + symbol_width(value))];
    }
};

struct Model {
    array<Prefix, max_contexts> codes;
    Prefix                      tree;
    bool                        runs {};
    unsigned                    contexts;

    void tree_tokens(const Strategy& s, auto emit) const {
        for (unsigned c = contexts; c > 0; --c) {
            if (c > 1) {
                emit(1u);
                emit(2 * (c - 2));
            }
            emit(0u);
            emit(s.predictor[usize(c - 1)]);
            emit(packed(s.bias[usize(c - 1)]));
            emit(0u);
            emit(0u);
        }
    }

    void train(const Strategy& s, slice<Stats> stats, bool use_runs) {
        runs     = use_runs;
        contexts = s.contexts;
        Histogram counts {};
        tree_tokens(s, [&](unsigned v) {
            ++counts[usize(symbol_width(v))];
        });
        tree.build(counts.as_slice());
        for (unsigned i = 0; i < contexts; ++i) {
            counts = {};
            for (const auto& group : stats) {
                const auto& f = group.frequencies[usize(i)];
                for (usize j {}; j < counts.len(); ++j)
                    counts[j] += rstd::min(~0u - counts[j], f[j]);
            }
            codes[usize(i)].build(counts.as_slice());
        }
    }

    void describe(auto& bits, const Strategy& s) const {
        bits.write(1, 1);
        bits.write(1, 1);
        write_single_code(bits, tree);
        tree_tokens(s, [&](unsigned v) {
            emit_uint(bits, tree, v);
        });
        bits.write(1, runs);
        if (runs) {
            bits.write(2, 3);
            bits.write(15, run_symbol - 8);
            bits.write(2, 0);
            bits.write(4, 0);
        }
        const unsigned total = contexts + unsigned(runs);
        if (total > 1) {
            const auto n = symbol_width(total - 1);
            bits.write(1, 1);
            bits.write(2, n);
            for (unsigned i = contexts; i > 0; --i) bits.write(n, i - 1);
            if (runs) bits.write(n, contexts);
        }
        bits.write(1, 1);
        for (unsigned i = 0; i < total; ++i) bits.write(4, 0);
        for (unsigned i = 0; i < contexts; ++i) write_alphabet(bits, codes[usize(i)].alphabet);
        if (runs) write_alphabet(bits, 2);
        for (unsigned i = 0; i < contexts; ++i) codes[usize(i)].describe(bits);
        // Distance context has the single spatial symbol for the preceding sample.
        if (runs) {
            bits.write(2, 1);
            bits.write(2, 0);
            bits.write(1, 1);
        }
        bits.write(2, 3);
        if (s.palette) {
            bits.write(2, 1);
            bits.write(2, 1);
            bits.write(5, 0);
            bits.write(2, s.table.components == 3 ? 1 : 2);
            if (s.table.count == 256) {
                bits.write(2, 1);
                bits.write(10, 0);
            } else {
                bits.write(2, 0);
                bits.write(8, s.table.count);
            }
            bits.write(6, 0);
        } else if (s.transform) {
            bits.write(2, 1);
            bits.write(2, 0);
            bits.write(5, 0);
            if (s.transform == 6)
                bits.write(2, 0);
            else {
                bits.write(2, 2);
                bits.write(4, s.transform - 2);
            }
        } else
            bits.write(2, 0);
    }

    auto payload_bits(const Stats& stats) -> rstd::uint64_t {
        rstd::uint64_t n = 0;
        for (unsigned i = 0; i < contexts; ++i) {
            const auto& code = codes[usize(i)];
            for (unsigned j = 0; j < code.alphabet; ++j) {
                const auto token = j >= run_symbol ? j - run_symbol : j;
                const auto bits =
                    (code.used == 1 ? 0 : code.lengths[usize(j)]) + (token ? token - 1 : 0);
                n += rstd::uint64_t(stats.frequencies[usize(i)][usize(j)]) * bits;
            }
        }
        return n;
    }
};

void write_patches(auto& bits, const RasterInput& input) {
    if (input.patches.is_empty()) return;
    auto symbols = [&](auto emit) {
        emit(static_cast<unsigned>(input.patches.len().to_primitive()));
        for (auto p : input.patches) {
            emit(p.source);
            emit(p.sx);
            emit(p.sy);
            emit(p.width - 1);
            emit(p.height - 1);
            emit(0u);
            emit(p.x);
            emit(p.y);
            for (unsigned i = 0; i <= input.extras; ++i) emit(1u);
        }
    };
    Histogram counts {};
    symbols([&](unsigned v) {
        ++counts[usize(symbol_width(v))];
    });
    Prefix code;
    code.build(counts.as_slice());
    write_single_code(bits, code);
    symbols([&](unsigned v) {
        emit_uint(bits, code, v);
    });
}

struct Raster {
    const RasterInput& input;
    const Strategy&    strategy;
    GroupGrid          grid;
    Samples            source;

    auto has_dc() const -> bool {
        for (auto c : input.channels)
            if (c.shift == 3) return true;
        return false;
    }
    auto tiled(unsigned id) const -> bool {
        return id > 0 && (id >= grid.first_group() || (id <= grid.dc_groups && has_dc()));
    }

    void plane(unsigned width, unsigned height, unsigned channel, auto sample, auto& emit) const {
        const auto           context   = rstd::min(channel, strategy.contexts - 1);
        const auto           predictor = strategy.predictor[usize(context)];
        array<int, tile_dim> previous {};
        unsigned             last = 0, repeat = 0;
        auto                 flush = [&]() {
            if (repeat) emit(context, last, repeat);
        };
        for (unsigned y = 0; y < height; ++y) {
            int left = previous[usize()], nw = left;
            for (unsigned x = 0; x < width; ++x) {
                const int       top = y ? previous[usize(x)] : left;
                const Neighbors neighbors { left, top, nw, top, left, top, top };
                const int  prediction = predictor == 5 && input.single.is_empty()
                                            ? clamped_gradient(left, top, nw)
                                            : static_cast<int>(neighbors.predict(predictor, 0)) +
                                                  strategy.bias[usize(context)];
                const int  v          = sample(x, y);
                const auto value = packed(static_cast<int>(unsigned(v) - unsigned(prediction)));
                if (! strategy.runs)
                    emit(context, value, 1u);
                else if (value == last)
                    ++repeat;
                else {
                    flush();
                    last   = value;
                    repeat = 1;
                }
                previous[usize(x)] = v;
                nw                 = top;
                left               = v;
            }
        }
        flush();
    }

    void visit(unsigned id, auto emit) const {
        const bool split = grid.first_group() != 0;
        if (! id && strategy.palette) {
            const auto& table = strategy.table;
            plane(
                table.count,
                table.components,
                0,
                [&](unsigned x, unsigned y) {
                    return int((table.colors[usize(x)] >> (8 * y)) & 255u);
                },
                emit);
        }
        if (split && ! tiled(id)) return;
        const bool dc      = split && id < grid.first_group();
        const auto columns = dc ? (grid.groups_x + 7) / 8 : grid.groups_x;
        const auto index   = dc ? id - 1 : id - grid.first_group();
        const auto gx = index % columns, gy = index / columns;
        unsigned   channel = 0;
        if (! dc) {
            const auto x0 = gx * tile_dim, y0 = gy * tile_dim;
            const auto w = rstd::min(tile_dim, input.width.to_primitive() - x0);
            const auto h = rstd::min(tile_dim, input.height.to_primitive() - y0);
            if (input.components) {
                for (unsigned c = 0; c < input.components; ++c) {
                    plane(
                        w,
                        h,
                        c,
                        [&](unsigned x, unsigned y) {
                            const auto i = ((usize(y0 + y) * usize(input.width.to_primitive()) +
                                             usize(x0 + x)) *
                                            usize(input.components)) +
                                           usize(c);
                            if (! input.half.is_empty())
                                return static_cast<int>(input.half[i].to_primitive());
                            return static_cast<int>(input.single[i].to_bits().to_primitive());
                        },
                        emit);
                }
                return;
            }
            if (strategy.palette) {
                plane(
                    w,
                    h,
                    0,
                    [&](unsigned x, unsigned y) {
                        return strategy.table.index(source, source.offset(x0 + x, y0 + y));
                    },
                    emit);
                return;
            }
            for (unsigned c = 0; c < source.stride / source.bytes; ++c) {
                plane(
                    w,
                    h,
                    channel++,
                    [&](unsigned x, unsigned y) {
                        const auto at = source.offset(x0 + x, y0 + y);
                        if (strategy.transform == 10 && c < 3) {
                            const int g = source.read(at, 1);
                            return c ? source.read(at, c == 1 ? 2 : 0) - g : g;
                        }
                        if (strategy.transform == 6 && c < 3) return source.rgb(at, 6)[usize(c)];
                        return source.read(at, c);
                    },
                    emit);
            }
        }
        for (usize i {}; i < input.extra.len(); ++i) {
            const auto shift = input.channels[i].shift;
            if (split && dc != (shift == 3)) continue;
            const auto     image = Samples::from(input.extra[i]);
            const unsigned dim   = (dc ? 8 * tile_dim : tile_dim) >> shift;
            const auto     x0 = gx * dim, y0 = gy * dim;
            const auto     w = rstd::min(dim, image.view.width.to_primitive() - x0);
            const auto     h = rstd::min(dim, image.view.height.to_primitive() - y0);
            plane(
                w,
                h,
                channel++,
                [&](unsigned x, unsigned y) {
                    return image.read(image.offset(x0 + x, y0 + y), 0);
                },
                emit);
        }
    }

    auto measure(Model& model, slice<Stats> stats, mut_ref<unsigned[]> sizes, bool runs) const
        -> rstd::uint64_t {
        model.train(strategy, stats, runs);
        BitCount head;
        write_patches(head, input);
        model.describe(head, strategy);
        BitCount       toc;
        rstd::uint64_t bytes = 0;
        for (unsigned i = 0; i < grid.section_count(); ++i) {
            auto bits = model.payload_bits(stats[usize(i)]) + (! i ? head.bits : tiled(i) ? 4 : 0);
            const auto n    = static_cast<unsigned>((bits + 7) / 8);
            sizes[usize(i)] = n;
            write_field(toc, section_fields, n).unwrap();
            bytes += n;
        }
        toc.align();
        return bytes + toc.bits / 8;
    }
    void write(BitWriter& writer, const Model& model, slice<unsigned> sizes) const {
        for (auto n : sizes) write_field(writer, section_fields, n).unwrap();
        writer.align();
        for (unsigned i = 0; i < grid.section_count(); ++i) {
            if (! i) {
                write_patches(writer, input);
                model.describe(writer, strategy);
            } else if (tiled(i))
                writer.write(4, 3);
            visit(i, [&](unsigned c, unsigned value, unsigned repeat) {
                const auto& code = model.codes[usize(c)];
                emit_uint(writer, code, value);
                if (model.runs && repeat >= 4)
                    emit_uint(writer, code, repeat - 4, run_symbol);
                else
                    for (unsigned j = 1; j < repeat; ++j) emit_uint(writer, code, value);
            });
            writer.align();
        }
    }
};
struct Candidate {
    Strategy         strategy;
    Model            model;
    Buffer<unsigned> sizes;
    rstd::uint64_t   bytes;
};

auto evaluate(const RasterInput& input, Strategy strategy, GroupGrid grid, Workspace& work)
    -> JxlResult<Candidate> {
    const auto   count = usize(grid.section_count());
    const Raster raster { input, strategy, grid, Samples::from(input.pixels) };
    auto         sizes = rstd_try(work.make<unsigned>(count));
    auto         stats = rstd_try(work.make<Stats>(count));
    auto         runs  = rstd_try(work.make<Stats>(strategy.runs ? count : usize()));
    for (unsigned i = 0; i < grid.section_count(); ++i) {
        auto& group = stats[usize(i)];
        raster.visit(i, [&](unsigned c, unsigned value, unsigned repeat) {
            const auto j = usize(symbol_width(value));
            group.frequencies[usize(c)][j] += repeat;
            if (strategy.runs) {
                auto& packed = runs[usize(i)];
                packed.frequencies[usize(c)][j] += repeat >= 4 ? 1 : repeat;
                if (repeat >= 4) packed.add(c, repeat - 4, run_symbol);
            }
        });
    }
    Model model {};
    auto  bytes = raster.measure(model, stats.as_slice(), sizes.deref_mut(), false);
    if (strategy.runs) {
        auto       trial = rstd_try(work.make<unsigned>(count));
        Model      alternative {};
        const auto n = raster.measure(alternative, runs.as_slice(), trial.deref_mut(), true);
        if (n < bytes) {
            model = alternative;
            bytes = n;
            sizes = rstd::move(trial);
        }
    }
    return Ok(Candidate { rstd::move(strategy), rstd::move(model), rstd::move(sizes), bytes });
}

auto choose(const RasterInput& input, LosslessEffort effort, GroupGrid grid, Workspace& work)
    -> JxlResult<Candidate> {
    auto selected = select_strategy(input, effort);
    if (effort != LosslessEffort::Best) return evaluate(input, rstd::move(selected), grid, work);
    auto baseline = select_strategy(input, LosslessEffort::Balanced);
    // The run trial also prices the same residuals without back references.
    if (baseline.transform == selected.transform && baseline.palette == selected.palette &&
        baseline.predictor == selected.predictor && baseline.bias == selected.bias)
        return evaluate(input, rstd::move(selected), grid, work);
    auto a = rstd_try(evaluate(input, rstd::move(selected), grid, work));
    auto b = rstd_try(evaluate(input, rstd::move(baseline), grid, work));
    if (b.bytes < a.bytes) return Ok(rstd::move(b));
    return Ok(rstd::move(a));
}
} // namespace

auto encode_modular(const RasterInput& input,
                    LosslessEffort     effort,
                    usize              limit,
                    Workspace&         work,
                    SharedAllocator    allocator,
                    FilePrefix         prefix,
                    usize&             offset) -> JxlResult<EncodedImage> {
    const auto grid  = rstd_try(GroupGrid::make({ input.width, input.height }, tile_dim));
    const auto count = usize(grid.section_count());
    if (limit < count) return Err(Error::LimitExceeded());
    auto         selected = rstd_try(choose(input, effort, grid, work));
    const auto   bytes    = selected.bytes;
    const Raster raster { input, selected.strategy, grid, Samples::from(input.pixels) };
    if (bytes > limit.to_primitive()) return Err(Error::LimitExceeded());
    BitWriter  writer { EncodedImage(rstd::move(allocator)) };
    const auto head   = prefix.metadata.len() + prefix.first_header.len();
    const auto stream = head + usize(bytes);
    const auto total  = rstd_try(prefix.size(stream, head + limit));
    if (writer.bytes.try_reserve_exact(total).is_err()) return Err(Error::Allocation());
    prefix.write(writer.bytes, stream);
    offset = writer.bytes.len();
    raster.write(writer, selected.model, selected.sizes.as_slice());
    return Ok(rstd::move(writer.bytes));
}
} // namespace lijxl
