module;
#include <rstd/macro.hpp>
module lijxl:icc;
import lijxl;
import :common;
import :entropy;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
auto byte_kind(unsigned byte, bool recent) noexcept -> unsigned {
    if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z')) return 0;
    if ((byte >= '0' && byte <= '9') || byte == '.' || byte == ',') return 1;
    if (! recent) return byte < 16 ? 2 : byte > 240 ? 3 : 4;
    if (byte < 2) return byte + 2;
    if (byte < 16) return 4;
    return byte == 255 ? 6 : byte > 240 ? 5 : 7;
}

struct IccSymbols {
    Bits&          bits;
    EntropyReader& reader;
    usize          start;
    unsigned       size;
    unsigned       pos {}, last {}, prior {};

    auto read() -> JxlResult<unsigned> {
        if (pos == size) return Err(Error::InvalidData());
        if (pos % 65536 == 0 && bits.position() - start < usize(pos / 32))
            return Err(Error::InvalidData());
        const auto context =
            pos <= 128 ? 0 : 1 + byte_kind(last, true) + 8 * byte_kind(prior, false);
        const auto value = rstd_try(reader.read(bits, context));
        if (value > 255) return Err(Error::InvalidData());
        ++pos;
        prior = last;
        last  = value;
        return Ok(value);
    }
};

struct IccCommands {
    slice<u8> bytes;
    usize     pos {};

    auto done() const -> bool { return pos == bytes.len(); }

    auto read() -> JxlResult<unsigned> {
        if (done()) return Err(Error::InvalidData());
        return Ok(unsigned(bytes[pos++].to_primitive()));
    }
};

auto read_base128(auto& input) -> JxlResult<rstd::uint64_t> {
    rstd::uint64_t value {};
    for (unsigned shift = 0; shift <= 63; shift += 7) {
        const auto part = rstd_try(input.read());
        if (shift == 63 && part > 1) return Err(Error::InvalidData());
        value |= rstd::uint64_t(part & 127) << shift;
        if (part < 128) return Ok(value);
    }
    return Err(Error::InvalidData());
}

constexpr auto keyword(slice<u8> text) noexcept -> unsigned {
    return u32::from_be_bytes({ text[usize(0)], text[usize(1)], text[usize(2)], text[usize(3)] })
        .to_primitive();
}

constexpr array<unsigned, 17> tag_names {
    keyword("cprt"_bytes), keyword("wtpt"_bytes), keyword("bkpt"_bytes), keyword("rXYZ"_bytes),
    keyword("gXYZ"_bytes), keyword("bXYZ"_bytes), keyword("kXYZ"_bytes), keyword("rTRC"_bytes),
    keyword("gTRC"_bytes), keyword("bTRC"_bytes), keyword("kTRC"_bytes), keyword("chad"_bytes),
    keyword("desc"_bytes), keyword("chrm"_bytes), keyword("dmnd"_bytes), keyword("dmdd"_bytes),
    keyword("lumi"_bytes)
};

constexpr array<unsigned, 8> type_names { keyword("XYZ "_bytes), keyword("desc"_bytes),
                                          keyword("text"_bytes), keyword("mluc"_bytes),
                                          keyword("para"_bytes), keyword("curv"_bytes),
                                          keyword("sf32"_bytes), keyword("gbd "_bytes) };

auto predicted_tag_size(unsigned tag, rstd::uint64_t previous) -> rstd::uint64_t {
    switch (tag) {
    case keyword("rXYZ"_bytes):
    case keyword("gXYZ"_bytes):
    case keyword("bXYZ"_bytes):
    case keyword("kXYZ"_bytes):
    case keyword("wtpt"_bytes):
    case keyword("bkpt"_bytes):
    case keyword("lumi"_bytes): return 20;
    default: return previous;
    }
}

struct IccHeaderPrediction {
    array<unsigned, 32> words {};
    explicit IccHeaderPrediction(unsigned size) {
        words[usize(0)]  = size;
        words[usize(2)]  = 4u << 24;
        words[usize(3)]  = keyword("mntr"_bytes);
        words[usize(4)]  = keyword("RGB "_bytes);
        words[usize(5)]  = keyword("XYZ "_bytes);
        words[usize(9)]  = keyword("acsp"_bytes);
        words[usize(17)] = 0xf6d6;
        words[usize(18)] = 0x10000;
        words[usize(19)] = 0xd32d;
    }
    auto predict(unsigned pos, const auto& bytes) -> unsigned {
        if (pos == 41) {
            if (bytes[usize(40)] == u8('A')) words[usize(10)] = keyword("APPL"_bytes);
            if (bytes[usize(40)] == u8('M')) words[usize(10)] = keyword("MSFT"_bytes);
        } else if (pos == 42 && bytes[usize(40)] == u8('S')) {
            if (bytes[usize(41)] == u8('G')) words[usize(10)] = keyword("SGI "_bytes);
            if (bytes[usize(41)] == u8('U')) words[usize(10)] = keyword("SUNW"_bytes);
        }
        return pos >= 80 && pos < 84 ? u8(bytes[usize(pos - 76)]).to_primitive()
                                     : words[usize(pos / 4)] >> (24 - 8 * (pos % 4));
    }
};

struct IccOutput {
    IccSymbols&   data;
    IccCommands   commands;
    mut_ref<u8[]> bytes;
    unsigned      size;
    unsigned      pos {};

    auto header() -> JxlResult<empty> {
        IccHeaderPrediction header(size);
        for (; pos < rstd::min(size, 128u); ++pos) {
            const auto prediction = header.predict(pos, bytes);
            bytes[usize(pos)]     = u8((rstd_try(data.read()) + prediction) & 255);
        }
        return Ok(empty {});
    }

    auto word(rstd::uint64_t value) -> JxlResult<empty> {
        if (value > 0xffffffffu || size - pos < 4) return Err(Error::InvalidData());
        for (const auto byte : u32(static_cast<unsigned>(value)).to_be_bytes())
            bytes[usize(pos++)] = u8(byte);
        return Ok(empty {});
    }

    auto tag_name(unsigned code) -> JxlResult<unsigned> {
        if (code == 1) {
            unsigned name = 0;
            for (unsigned i = 0; i < 4; ++i) name = (name << 8) | rstd_try(data.read());
            return Ok(name);
        }
        if (code == 2) return Ok(keyword("rTRC"_bytes));
        if (code == 3) return Ok(keyword("rXYZ"_bytes));
        if (usize(code - 4) >= tag_names.len()) return Err(Error::InvalidData());
        return Ok(tag_names[usize(code - 4)]);
    }

    auto tags() -> JxlResult<empty> {
        const auto count = rstd_try(read_base128(commands));
        if (! count) return Ok(empty {});
        rstd_try(word(count - 1));
        auto           offset = 128 + 12 * (count - 1);
        rstd::uint64_t length {};
        while (! commands.done()) {
            const auto command = rstd_try(commands.read());
            const auto code    = command & 63;
            if (! code) break;
            const auto name = rstd_try(tag_name(code));
            offset          = command & 64 ? rstd_try(read_base128(commands)) : offset + length;
            length =
                command & 128 ? rstd_try(read_base128(commands)) : predicted_tag_size(name, length);
            rstd_try(word(name));
            rstd_try(word(offset));
            rstd_try(word(length));
            if (code == 2 || code == 3) {
                // Following offsets are predicted from the red entry even for a triplet.
                auto step = code == 3 ? length : 0;
                rstd_try(word(code == 3 ? keyword("gXYZ"_bytes) : keyword("gTRC"_bytes)));
                rstd_try(word(offset + step));
                rstd_try(word(length));
                rstd_try(word(code == 3 ? keyword("bXYZ"_bytes) : keyword("bTRC"_bytes)));
                rstd_try(word(offset + 2 * step));
                rstd_try(word(length));
            }
        }
        return Ok(empty {});
    }

    auto insert(rstd::uint64_t count, unsigned width = 1) -> JxlResult<empty> {
        if (count > size - pos || count > data.size - data.pos) return Err(Error::InvalidData());
        if (! count) return Ok(empty {});
        const auto n = static_cast<unsigned>(count);
        if (width == 1) {
            for (unsigned i = 0; i < n; ++i) bytes[usize(pos++)] = u8(rstd_try(data.read()));
            return Ok(empty {});
        }
        // The last plane may be short. Its bytes belong to the first columns.
        const auto columns = (n + width - 1) / width;
        const auto planes  = n / columns;
        const auto tail    = n % columns;
        for (unsigned plane = 0; plane < planes + (tail != 0); ++plane) {
            const auto length = plane == planes ? tail : columns;
            for (unsigned i = 0; i < length; ++i) {
                const auto dest    = pos + plane + i * planes + rstd::min(i, tail);
                bytes[usize(dest)] = u8(rstd_try(data.read()));
            }
        }
        pos += n;
        return Ok(empty {});
    }

    auto load(unsigned start, unsigned width) const -> unsigned {
        unsigned value = 0;
        for (unsigned i = 0; i < width; ++i)
            value = (value << 8) | u8(bytes[usize(start + i)]).to_primitive();
        return value;
    }

    auto predict() -> JxlResult<empty> {
        const auto flags = rstd_try(commands.read());
        const auto width = (flags & 3) + 1;
        const auto order = (flags >> 2) & 3;
        if (width == 3 || order == 3) return Err(Error::InvalidData());
        const auto spacing = flags & 16 ? rstd_try(read_base128(commands)) : width;
        if (spacing < width || spacing > (pos - 1) / 4) return Err(Error::InvalidData());
        const auto stride = static_cast<unsigned>(spacing);
        const auto first  = pos;
        const auto count  = rstd_try(read_base128(commands));
        rstd_try(insert(count, width));
        for (auto at = first; at < pos;) {
            const auto a          = load(at - stride, width);
            auto       prediction = a;
            if (order) {
                const auto b = load(at - 2 * stride, width);
                prediction   = order == 1 ? 2 * a - b : 3 * (a - b) + load(at - 3 * stride, width);
            }
            for (unsigned i = 0; i < width && at < pos; ++i) {
                const auto residual = u8(bytes[usize(at)]).to_primitive();
                const auto byte     = prediction >> (8 * (width - 1 - i));
                bytes[usize(at++)]  = u8((residual + byte) & 255);
            }
        }
        return Ok(empty {});
    }

    auto decode() -> JxlResult<empty> {
        rstd_try(header());
        if (pos == size && ! commands.done()) return Err(Error::InvalidData());
        if (pos < size) rstd_try(tags());
        while (! commands.done()) {
            const auto command = rstd_try(commands.read());
            if (command >= 1 && command <= 3) {
                const auto count = rstd_try(read_base128(commands));
                rstd_try(insert(count, 1u << (command - 1)));
            } else if (command == 4) {
                rstd_try(predict());
            } else if (command == 10) {
                rstd_try(word(keyword("XYZ "_bytes)));
                rstd_try(word(0));
                rstd_try(insert(12));
            } else if (command >= 16 && usize(command - 16) < type_names.len()) {
                rstd_try(word(type_names[usize(command - 16)]));
                rstd_try(word(0));
            } else {
                return Err(Error::InvalidData());
            }
        }
        if (pos != size || data.pos != data.size) return Err(Error::InvalidData());
        return Ok(empty {});
    }
};

auto icc_residuals(slice<u8> bytes, auto emit) -> unsigned {
    const auto          size = static_cast<unsigned>(bytes.len().to_primitive());
    IccHeaderPrediction header(size);
    unsigned            count  = 0;
    auto                varint = [&](unsigned n) {
        do {
            emit((n & 127) | (n >= 128 ? 128u : 0u));
            ++count;
            n >>= 7;
        } while (n);
    };
    varint(size);
    const auto tail     = size - 128;
    unsigned   commands = 3;
    for (auto n = tail; n >= 128; n >>= 7) ++commands;
    varint(commands);
    varint(0); // No predicted tag directory.
    varint(1); // Literal profile data after the header.
    varint(tail);
    for (unsigned i = 0; i < size; ++i) {
        const auto prediction = i < 128 ? header.predict(i, bytes) : 0u;
        emit((bytes[usize(i)].to_primitive() - prediction) & 255);
    }
    return count + size;
}

auto read_icc(Bits& bits, Workspace& work, usize max_bytes) -> JxlResult<Buffer<u8>> {
    const auto start   = bits.position();
    const auto encoded = rstd_try(read_varint(bits));
    if (encoded > (1u << 28) || (encoded > 65536 && encoded - 65536 > max_bytes.to_primitive()))
        return Err(Error::LimitExceeded());
    const auto count  = static_cast<unsigned>(encoded);
    auto       code   = rstd_try(EntropyCode::read(bits, 41, work));
    auto       reader = rstd_try(EntropyReader::begin(bits, code, work, usize(count)));
    IccSymbols symbols { bits, reader, start, count };
    const auto size = rstd_try(read_base128(symbols));
    if (size > 0xffffffffu) return Err(Error::InvalidData());
    if (size > max_bytes.to_primitive()) return Err(Error::LimitExceeded());
    const auto command_size = rstd_try(read_base128(symbols));
    const auto remaining    = count - symbols.pos;
    // A command emits at most three directory entries in addition to its data.
    if (command_size > remaining || encoded > size + 65536 ||
        size > remaining - command_size + 36 * command_size)
        return Err(Error::InvalidData());
    auto commands = rstd_try(work.make<u8>(usize(static_cast<unsigned>(command_size))));
    for (auto byte : commands) byte = u8(rstd_try(symbols.read()));
    const auto length = static_cast<unsigned>(size);
    auto       result = rstd_try(work.make<u8>(usize(length)));
    IccOutput  output { symbols, { commands.as_slice() }, result.deref_mut(), length };
    rstd_try(output.decode());
    rstd_try(reader.finish());
    return Ok(rstd::move(result));
}
auto read_icc_profile(Bits& bits, Workspace& work, usize max_bytes)
    -> JxlResult<licolor::icc::Profile> {
    auto bytes   = rstd_try(read_icc(bits, work, max_bytes));
    auto profile = licolor::icc::Profile::from_bytes(rstd::move(bytes), work.available_bytes());
    if (profile.is_err()) return Err(color_error(profile.unwrap_err()));
    return Ok(profile.unwrap());
}
} // namespace lijxl
