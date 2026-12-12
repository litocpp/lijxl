module;
#include <rstd/macro.hpp>
module lijxl:entropy;
import lijxl;
import :common;
import licompto;

using namespace rstd::prelude;

namespace lijxl
{
auto entropy_bit_width(unsigned value) noexcept -> unsigned {
    unsigned width = 0;
    for (; value; value >>= 1) ++width;
    return width;
}

auto entropy_var_uint(Bits& bits, unsigned width) -> JxlResult<unsigned> {
    if (! rstd_try(bits.read(1))) return Ok(0u);
    const auto count = rstd_try(bits.read(width));
    return Ok((1u << count) | rstd_try(bits.read(count)));
}

struct HybridUint {
    unsigned split {}, high {}, low {};

    static auto read(Bits& bits, unsigned alphabet_bits) -> JxlResult<HybridUint> {
        HybridUint result;
        result.split = rstd_try(bits.read(entropy_bit_width(alphabet_bits)));
        if (result.split > alphabet_bits) return Err(Error::InvalidData());
        if (result.split < alphabet_bits) {
            result.high = rstd_try(bits.read(entropy_bit_width(result.split)));
            if (result.high > result.split) return Err(Error::InvalidData());
            result.low = rstd_try(bits.read(entropy_bit_width(result.split - result.high)));
            if (result.low + result.high > result.split) return Err(Error::InvalidData());
        }
        return Ok(result);
    }

    auto decode(Bits& bits, unsigned token) const -> JxlResult<unsigned> {
        const auto first = 1u << split;
        if (token < first) return Ok(token);
        const auto exponent = split + ((token - first) >> (high + low));
        if (exponent > 31) return Err(Error::InvalidData());
        const auto middle_bits = exponent - high - low;
        const auto middle      = rstd_try(bits.read(middle_bits));
        const auto leading     = (1u << high) | ((token >> low) & ((1u << high) - 1));
        return Ok((((leading << middle_bits) | middle) << low) | (token & ((1u << low) - 1)));
    }
};

using PrefixTable = licompto::CanonicalHuffmanView<15>;

auto prefix_symbol(Bits& bits, const PrefixTable& table) -> JxlResult<unsigned> {
    if (table.symbol_count() == 1)
        return Ok(table.lookup(table.max_length(), 0).unwrap().to_primitive());
    unsigned code = 0;
    for (unsigned length = 1; length <= table.max_length(); ++length) {
        code = (code << 1) | rstd_try(bits.read(1));
        if (auto symbol = table.lookup(length, code)) return Ok(symbol->to_primitive());
    }
    return Err(Error::InvalidData());
}

auto read_simple_lengths(Bits& bits, mut_ref<unsigned[]> lengths) -> JxlResult<empty> {
    const auto count = 1 + rstd_try(bits.read(2));
    const auto width = entropy_bit_width(static_cast<unsigned>(lengths.len().to_primitive()) - 1);
    array<usize, 4> indices {};
    for (unsigned i = 0; i < count; ++i) {
        const auto index = usize(rstd_try(bits.read(width)));
        if (index >= lengths.len() || lengths[index]) return Err(Error::InvalidData());
        indices[usize(i)] = index;
        lengths[index]    = count < 3 ? 1 : 2;
    }
    if (count == 3) lengths[indices[usize(0)]] = 1;
    if (count == 4 && rstd_try(bits.read(1))) {
        lengths[indices[usize(0)]] = 1;
        lengths[indices[usize(2)]] = 3;
        lengths[indices[usize(3)]] = 3;
    }
    return Ok(empty {});
}

auto read_code_length(Bits& bits) -> JxlResult<unsigned> {
    switch (rstd_try(bits.read(2))) {
    case 0: return Ok(0u);
    case 1: return Ok(4u);
    case 2: return Ok(3u);
    default:
        if (! rstd_try(bits.read(1))) return Ok(2u);
        return Ok(rstd_try(bits.read(1)) ? 5u : 1u);
    }
}

auto read_prefix_lengths(Bits& bits, mut_ref<unsigned[]> lengths) -> JxlResult<empty> {
    if (lengths.len() == usize(1)) {
        lengths[usize()] = 1;
        return Ok(empty {});
    }
    const auto skip = rstd_try(bits.read(2));
    if (skip == 1) return read_simple_lengths(bits, lengths);

    array<unsigned, 18> meta_lengths {};
    int                 space = 32;
    for (usize i(skip); i < code_length_order.len() && space > 0; ++i) {
        const auto size = rstd_try(read_code_length(bits));
        if (size) space -= 32 >> size;
        meta_lengths[usize(code_length_order[i])] = size;
    }
    array<u16, 18> storage {};
    auto parsed = PrefixTable::from_lengths(meta_lengths.as_slice(), storage.as_mut_slice(), 5);
    if (parsed.is_err() || (! parsed->complete() && parsed->symbol_count() != 1))
        return Err(Error::InvalidData());

    space                 = 1 << 15;
    unsigned last_nonzero = 8;
    unsigned repeated = 0, repeat = 0;
    usize    next {};
    while (space > 0 && next < lengths.len()) {
        const auto token  = rstd_try(prefix_symbol(bits, *parsed));
        unsigned   length = token, count = 1;
        if (token < 16) {
            repeat = 0;
            if (length) last_nonzero = length;
        } else {
            const auto extra = token - 14;
            length           = token == 16 ? last_nonzero : 0;
            if (length != repeated) repeat = 0;
            repeated            = length;
            const auto previous = repeat;
            // Consecutive repeat tokens extend the same run.
            if (repeat) repeat = (repeat - 2) << extra;
            repeat += 3 + rstd_try(bits.read(extra));
            count = repeat - previous;
        }
        if (usize(count) > lengths.len() - next) return Err(Error::InvalidData());
        if (length) space -= static_cast<int>(count << (15 - length));
        for (unsigned i = 0; i < count; ++i) lengths[next++] = length;
    }
    if (space != 0) return Err(Error::InvalidData());
    return Ok(empty {});
}

constexpr unsigned ans_total = 4096;
constexpr unsigned ans_end   = 0x13u << 16;

auto read_ans_log(Bits& bits) -> JxlResult<unsigned> {
    switch (rstd_try(bits.read(3))) {
    case 0: return Ok(10u);
    case 2: return Ok(7u);
    case 3: return Ok(rstd_try(bits.read(1)) ? 1u : 3u);
    case 4: return Ok(6u);
    case 5: return Ok(8u);
    case 6: return Ok(9u);
    case 7: return Ok(rstd_try(bits.read(1)) ? 2u : 5u);
    default:
        if (rstd_try(bits.read(1))) return Ok(4u);
        if (rstd_try(bits.read(1))) return Ok(0u);
        if (rstd_try(bits.read(1))) return Ok(11u);
        return Ok(rstd_try(bits.read(1)) ? 13u : 12u);
    }
}

auto read_ans_counts(Bits& bits, mut_ref<unsigned[]> counts) -> JxlResult<empty> {
    if (rstd_try(bits.read(1))) {
        const bool pair  = rstd_try(bits.read(1));
        const auto first = usize(rstd_try(entropy_var_uint(bits, 3)));
        if (first >= counts.len()) return Err(Error::InvalidData());
        counts[first] = ans_total;
        if (pair) {
            const auto second = usize(rstd_try(entropy_var_uint(bits, 3)));
            if (second >= counts.len() || first == second) return Err(Error::InvalidData());
            counts[first]  = rstd_try(bits.read(12));
            counts[second] = ans_total - counts[first];
        }
        return Ok(empty {});
    }
    if (rstd_try(bits.read(1))) {
        const auto length = 1 + rstd_try(entropy_var_uint(bits, 3));
        if (usize(length) > counts.len()) return Err(Error::InvalidData());
        for (unsigned i = 0; i < length; ++i)
            counts[usize(i)] = ans_total / length + unsigned(i < ans_total % length);
        return Ok(empty {});
    }

    unsigned width = 0;
    while (width < 3 && rstd_try(bits.read(1))) ++width;
    const auto shift  = (1u << width) - 1 + rstd_try(bits.read(width));
    const auto length = 3 + rstd_try(entropy_var_uint(bits, 3));
    if (shift > 13 || usize(length) > counts.len()) return Err(Error::InvalidData());

    constexpr unsigned   repeat = 13;
    array<unsigned, 256> logs {};
    unsigned             largest = 0, omitted = 0;
    for (unsigned i = 0; i < length;) {
        const auto token = rstd_try(read_ans_log(bits));
        if (token == repeat) {
            const auto count = 4 + rstd_try(entropy_var_uint(bits, 3));
            if (count > length - i) return Err(Error::InvalidData());
            for (unsigned j = 0; j < count; ++j) logs[usize(i++)] = repeat;
        } else {
            if (token > largest) {
                largest = token;
                omitted = i;
            }
            logs[usize(i++)] = token;
        }
    }
    if (! largest || (omitted + 1 < length && logs[usize(omitted + 1)] == repeat))
        return Err(Error::InvalidData());

    unsigned remainder = ans_total;
    for (unsigned i = 0; i < length; ++i) {
        const auto token = logs[usize(i)];
        if (i == omitted || ! token) continue;
        unsigned count = 0;
        if (token == repeat) {
            if (i) count = counts[usize(i - 1)];
        } else {
            const auto exponent = token - 1;
            const auto drop     = (12 - exponent) / 2;
            const auto extra    = shift > drop ? rstd::min(exponent, shift - drop) : 0u;
            count = (1u << exponent) + (rstd_try(bits.read(extra)) << (exponent - extra));
        }
        if (count >= remainder) return Err(Error::InvalidData());
        remainder -= count;
        counts[usize(i)] = count;
    }
    counts[usize(omitted)] = remainder;
    return Ok(empty {});
}

struct AnsBucket {
    unsigned frequency {}, cutoff {}, alias {}, offset {};
};

auto make_ans_table(Bits& bits, unsigned alphabet, Workspace& work)
    -> JxlResult<Buffer<AnsBucket>> {
    array<unsigned, 256> counts {};
    rstd_try(read_ans_counts(bits, counts.as_mut_slice().subslice(usize(), usize(alphabet))));
    auto                 table    = rstd_try(work.make<AnsBucket>(usize(alphabet)));
    const auto           capacity = ans_total / alphabet;
    array<unsigned, 256> small {}, large {};
    usize                small_count {}, large_count {};
    auto                 classify = [&](unsigned index) {
        const auto size = table[usize(index)].cutoff;
        if (size < capacity) small[small_count++] = index;
        if (size > capacity) large[large_count++] = index;
    };
    for (unsigned i = 0; i < alphabet; ++i) {
        auto& bucket     = table[usize(i)];
        bucket.frequency = bucket.cutoff = counts[usize(i)];
        if (bucket.frequency == ans_total) {
            // A distribution with one symbol leaves the rANS state untouched.
            for (unsigned j = 0; j < alphabet; ++j) {
                auto& entry  = table[usize(j)];
                entry.cutoff = 0;
                entry.alias  = i;
                entry.offset = j * capacity;
            }
            return Ok(rstd::move(table));
        }
        classify(i);
    }
    while (large_count != usize()) {
        if (small_count == usize()) return Err(Error::InvalidData());
        const auto donor = large[--large_count];
        auto&      to    = table[usize(small[--small_count])];
        auto&      from  = table[usize(donor)];
        from.cutoff -= capacity - to.cutoff;
        to.alias  = donor;
        to.offset = from.cutoff - to.cutoff;
        classify(donor);
    }
    return Ok(rstd::move(table));
}

struct EntropyHistogram {
    HybridUint        integers;
    Buffer<u16>       symbols;
    PrefixTable       prefix;
    Buffer<AnsBucket> buckets;

    auto read_prefix(Bits& bits, unsigned alphabet, Workspace& work) -> JxlResult<empty> {
        auto lengths = rstd_try(work.make<unsigned>(usize(alphabet)));
        rstd_try(read_prefix_lengths(bits, lengths.deref_mut()));
        usize count {};
        for (auto length : lengths)
            if (length) ++count;
        symbols    = rstd_try(work.make<u16>(count));
        auto table = PrefixTable::from_lengths(lengths.as_slice(), symbols.deref_mut());
        if (table.is_err() || (! table->complete() && table->symbol_count() != 1))
            return Err(Error::InvalidData());
        prefix = table.unwrap();
        return Ok(empty {});
    }

    auto read_token(Bits& bits, unsigned& state) const -> JxlResult<unsigned> {
        if (buckets.is_empty()) return prefix_symbol(bits, prefix);
        const auto  size     = static_cast<unsigned>(buckets.len().to_primitive());
        const auto  capacity = ans_total / size;
        const auto  residue  = state & (ans_total - 1);
        auto        symbol   = residue / capacity;
        auto        offset   = residue % capacity;
        const auto& bucket   = buckets[usize(symbol)];
        if (offset >= bucket.cutoff) {
            symbol = bucket.alias;
            offset += bucket.offset;
        }
        state = (state >> 12) * buckets[usize(symbol)].frequency + offset;
        if (state < (1u << 16)) state = (state << 16) | rstd_try(bits.read(16));
        return Ok(symbol);
    }
};

auto read_context_map(Bits& bits, mut_ref<unsigned[]> clusters, Workspace& work)
    -> JxlResult<unsigned>;

class EntropyCode {
    Buffer<unsigned>         clusters_;
    Buffer<EntropyHistogram> histograms_;
    unsigned                 min_symbol_ {}, min_length_ {};
    HybridUint               length_;
    friend class EntropyReader;

public:
    static auto read(Bits& bits, unsigned contexts, Workspace& work, bool allow_lz77 = true)
        -> JxlResult<EntropyCode> {
        if (! contexts) return Err(Error::InvalidData());
        EntropyCode code;
        if (rstd_try(bits.read(1))) {
            if (! allow_lz77 || contexts == ~0u) return Err(Error::InvalidData());
            ++contexts;
            code.min_symbol_ = rstd_try(bits.field({ 0, 224 }, { 0, 512 }, { 0, 4096 }, { 15, 8 }));
            code.min_length_ = rstd_try(bits.field({ 0, 3 }, { 0, 4 }, { 2, 5 }, { 8, 9 }));
            code.length_     = rstd_try(HybridUint::read(bits, 8));
        }
        code.clusters_    = rstd_try(work.make<unsigned>(usize(contexts)));
        const auto count  = rstd_try(read_context_map(bits, code.clusters_.deref_mut(), work));
        const bool prefix = rstd_try(bits.read(1));
        const auto width  = prefix ? 15u : 5u + rstd_try(bits.read(2));
        code.histograms_  = rstd_try(work.make<EntropyHistogram>(usize(count)));
        for (auto& histogram : code.histograms_)
            histogram.integers = rstd_try(HybridUint::read(bits, width));
        if (prefix) {
            array<unsigned, 256> sizes {};
            for (unsigned i = 0; i < count; ++i) {
                const auto size = 1 + rstd_try(entropy_var_uint(bits, 4));
                if (size > (1u << width)) return Err(Error::InvalidData());
                sizes[usize(i)] = size;
            }
            for (unsigned i = 0; i < count; ++i)
                rstd_try(code.histograms_[usize(i)].read_prefix(bits, sizes[usize(i)], work));
        } else {
            for (auto& histogram : code.histograms_)
                histogram.buckets = rstd_try(make_ans_table(bits, 1u << width, work));
        }
        return Ok(rstd::move(code));
    }
};

struct Distance {
    int dx, dy;
};

// The spatial codes visit each radius in order of increasing horizontal offset.
constexpr auto spatial_distances = [] {
    array<Distance, 120> offsets {};
    usize                count {};
    for (int radius = 1; radius <= 8 * 8 + 7 * 7; ++radius) {
        for (int x = 0; x <= 8; ++x) {
            for (int y = 0; y <= 7; ++y) {
                if (x * x + y * y != radius) continue;
                offsets[count++] = { x, y };
                if (x && x != 8 && y) offsets[count++] = { -x, y };
            }
        }
    }
    return offsets;
}();

class EntropyReader {
    static constexpr unsigned window_size = 1u << 20;
    const EntropyCode&        code_;
    unsigned                  state_ = ans_end;
    Buffer<unsigned>          history_;
    unsigned                  next_ {}, available_ {}, distance_ {}, run_ {};

    explicit EntropyReader(const EntropyCode& code): code_(code) {}

    auto back_reference(Bits& bits, unsigned token, unsigned multiplier) -> JxlResult<empty> {
        const auto length = rstd_try(code_.length_.decode(bits, token - code_.min_symbol_));
        if (length > ~0u - code_.min_length_) return Err(Error::InvalidData());
        run_                      = code_.min_length_ + length;
        const auto  cluster       = code_.clusters_[code_.clusters_.len() - usize(1)];
        const auto& histogram     = code_.histograms_[usize(cluster)];
        const auto  integers      = histogram.integers;
        const auto  symbol        = rstd_try(histogram.read_token(bits, state_));
        const auto  encoded       = rstd_try(integers.decode(bits, symbol));
        const auto  spatial_count = multiplier ? 120u : 0u;
        if (encoded < spatial_count) {
            const auto offset = spatial_distances[usize(encoded)];
            const auto delta  = rstd::int64_t(offset.dy) * multiplier + offset.dx;
            distance_         = delta <= 1            ? 1u
                                : delta > window_size ? window_size
                                                      : static_cast<unsigned>(delta);
        } else {
            distance_ = rstd::min(encoded - spatial_count, window_size - 1) + 1;
        }
        distance_ = rstd::min(available_, distance_);
        return Ok(empty {});
    }

public:
    static auto begin(Bits&              bits,
                      const EntropyCode& code,
                      Workspace&         work,
                      usize symbol_limit = usize(window_size)) -> JxlResult<EntropyReader> {
        EntropyReader reader(code);
        if (! code.histograms_[usize()].buckets.is_empty()) reader.state_ = rstd_try(bits.read(32));
        if (code.min_length_)
            reader.history_ =
                rstd_try(work.make<unsigned>(rstd::min(symbol_limit, usize(window_size))));
        return Ok(rstd::move(reader));
    }

    auto read(Bits& bits, unsigned context, unsigned distance_multiplier = 0)
        -> JxlResult<unsigned> {
        if (usize(context) >= code_.clusters_.len()) return Err(Error::InvalidData());
        unsigned value = 0;
        if (! run_) {
            const auto& histogram = code_.histograms_[usize(code_.clusters_[usize(context)])];
            const auto  integers  = histogram.integers;
            const auto  token     = rstd_try(histogram.read_token(bits, state_));
            if (! code_.min_length_) return integers.decode(bits, token);
            if (token >= code_.min_symbol_)
                rstd_try(back_reference(bits, token, distance_multiplier));
            else
                value = rstd_try(integers.decode(bits, token));
        }
        if (usize(next_) >= history_.len()) return Err(Error::InvalidData());
        if (run_) {
            // At position zero a match expands to zeros.
            if (distance_) value = history_[usize((next_ - distance_) & (window_size - 1))];
            --run_;
        }
        history_[usize(next_)] = value;
        next_                  = (next_ + 1) & (window_size - 1);
        if (available_ < window_size) ++available_;
        return Ok(value);
    }

    auto finish() const -> JxlResult<empty> {
        if (state_ != ans_end) return Err(Error::InvalidData());
        return Ok(empty {});
    }
};

auto read_context_map(Bits& bits, mut_ref<unsigned[]> clusters, Workspace& work)
    -> JxlResult<unsigned> {
    if (clusters.is_empty()) return Err(Error::InvalidData());
    if (clusters.len() == usize(1)) {
        clusters[usize()] = 0;
        return Ok(1u);
    }
    if (rstd_try(bits.read(1))) {
        const auto width = rstd_try(bits.read(2));
        if (! width) {
            for (auto& cluster : clusters) cluster = 0;
            return Ok(1u);
        }
        for (auto& cluster : clusters) cluster = rstd_try(bits.read(width));
    } else {
        const bool mtf = rstd_try(bits.read(1));
        // At two contexts a nested LZ77 distance map would recurse indefinitely.
        auto model  = rstd_try(EntropyCode::read(bits, 1, work, clusters.len() > usize(2)));
        auto reader = rstd_try(EntropyReader::begin(bits, model, work, clusters.len()));
        array<unsigned, 256> order {};
        if (mtf)
            for (unsigned i = 0; i < 256; ++i) order[usize(i)] = i;
        for (auto& cluster : clusters) {
            const auto index = rstd_try(reader.read(bits, 0));
            if (index >= 256) return Err(Error::InvalidData());
            cluster = index;
            if (mtf) {
                cluster = order[usize(index)];
                for (unsigned i = index; i; --i) order[usize(i)] = order[usize(i - 1)];
                order[usize()] = cluster;
            }
        }
        rstd_try(reader.finish());
    }
    array<bool, 256> seen {};
    unsigned         count = 0;
    for (auto index : clusters) {
        seen[usize(index)] = true;
        count              = rstd::cmp::max(count, index + 1);
    }
    for (unsigned i = 0; i < count; ++i) {
        if (! seen[usize(i)]) return Err(Error::InvalidData());
    }
    return Ok(count);
}

auto read_permutation(Bits&          bits,
                      EntropyReader& reader,
                      unsigned       skip,
                      unsigned       count,
                      Workspace&     work,
                      auto&&         assign) -> JxlResult<empty> {
    if (skip > count || count > 65536) return Err(Error::InvalidData());
    const auto context = [](unsigned value) {
        return rstd::min(7u, entropy_bit_width(value));
    };
    const auto length = rstd_try(reader.read(bits, context(count)));
    const auto size   = count - skip;
    if (length > size) return Err(Error::InvalidData());
    for (unsigned i = 0; i < skip; ++i) assign(i, i);
    if (! length) {
        for (unsigned i = skip; i < count; ++i) assign(i, i);
        return Ok(empty {});
    }

    // Fenwick counts select the nth unused position after the fixed prefix.
    auto available = rstd_try(work.make<unsigned>(usize(size + 1)));
    for (unsigned i = 1; i <= size; ++i) available[usize(i)] = i & -i;
    const auto top_bit  = 1u << (entropy_bit_width(size) - 1);
    unsigned   previous = 0;
    for (unsigned id = 0; id < size; ++id) {
        unsigned rank = 0;
        if (id < length) rank = rstd_try(reader.read(bits, context(previous)));
        if (rank >= size - id) return Err(Error::InvalidData());
        previous          = rank;
        unsigned position = 0;
        for (unsigned step = top_bit; step != 0; step >>= 1) {
            const auto next = position + step;
            if (next <= size && available[usize(next)] <= rank) {
                rank -= available[usize(next)];
                position = next;
            }
        }
        assign(skip + id, skip + position);
        for (unsigned i = position + 1; i <= size; i += i & -i) --available[usize(i)];
    }
    return Ok(empty {});
}
} // namespace lijxl
