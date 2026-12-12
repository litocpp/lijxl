module;
#include <rstd/macro.hpp>
module lijxl:input;
import lijxl;
import :common;
import :container;

using namespace rstd::prelude;

namespace lijxl
{
struct CodestreamInput {
    ContainerState&                                   source;
    Option<Box<dyn<rstd::io::Read>, SharedAllocator>> reader {};
    bool                                              closed = ! source.streaming;
    bool                                              dirty {};
    usize                                             offset {}, retry_at {}, bit {};

    auto refresh() -> JxlResult<empty> {
        if (dirty) {
            rstd_try(source.scan(closed));
            dirty = false;
        }
        return Ok(empty {});
    }

    auto more(usize request) -> JxlResult<bool>;
    auto ensure(usize required, bool hint = false) -> JxlResult<bool>;
    auto finish() -> JxlResult<empty>;

    template<typename T>
    auto parse(auto read) -> JxlResult<Option<T>> {
        for (;;) {
            if (! rstd_try(ensure(retry_at, true))) return Ok(Option<T> {});
            Bits bits(source.stream.subslice(offset, source.stream.len() - offset));
            rstd_try(bits.skip(bit));
            auto result = read(bits);
            if (result.is_ok()) {
                offset += bits.position() / usize(8);
                bit      = bits.position() % usize(8);
                retry_at = {};
                return Ok(Some(result.unwrap()));
            }
            auto error = result.unwrap_err();
            if (! error.is_UnexpectedEof() || closed || source.full || source.assembled)
                return Err(rstd::move(error));
            // Bound repeated work on long incomplete ICC streams and permuted tables.
            const auto n = source.stream.len() - offset;
            retry_at     = offset + n + (n < usize(4096) ? usize(1) : n / usize(2));
            if (reader.is_none()) return Ok(Option<T> {});
        }
    }

    void rewind(usize start) {
        offset = start;
        bit = retry_at = usize();
    }
};

auto CodestreamInput::more(usize request) -> JxlResult<bool> {
    if (closed) return Err(Error::UnexpectedEof());
    if (reader.is_none()) return Ok(false);
    array<u8, 4096> buffer {};
    const auto      room = source.limits.max_input_bytes - source.storage.len();
    const auto count = rstd::min(buffer.len(), rstd::min(request, room.saturating_add(usize(1))));
    for (;;) {
        auto read =
            rstd::as<rstd::io::Read>(*reader).read(buffer.as_mut_slice().subslice(usize(), count));
        if (read.is_err()) {
            auto cause = read.unwrap_err();
            if (cause.kind() == rstd::io::ErrorKind { rstd::io::ErrorKind::Interrupted }) continue;
            return Err(Error::Io(rstd::move(cause)));
        }
        if (*read > count) return Err(Error::InvalidData());
        if (*read == usize()) {
            closed = true;
            reader = None();
        } else
            rstd_try(source.append(buffer.as_slice().subslice(usize(), *read)));
        dirty = true;
        rstd_try(refresh());
        return Ok(true);
    }
}

auto CodestreamInput::ensure(usize required, bool hint) -> JxlResult<bool> {
    while (source.stream.len() < required) {
        if (closed || source.full || source.assembled) {
            if (hint) break;
            return Err(Error::UnexpectedEof());
        }
        const auto request = rstd::cmp::max(usize(32), required - source.stream.len());
        if (! rstd_try(more(request))) return Ok(false);
    }
    return Ok(true);
}

auto CodestreamInput::finish() -> JxlResult<empty> {
    while (reader.is_some()) rstd_try(more(usize(4096)));
    if (source.stream.len() != offset) return Err(Error::InvalidData());
    return Ok(empty {});
}

} // namespace lijxl
