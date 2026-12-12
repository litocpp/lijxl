module;
#include <rstd/macro.hpp>
module lijxl:planes;
import lijxl;
import :common;
import :predict;

using namespace rstd::prelude;

namespace lijxl
{
struct Planes {
    Buffer<Plane> channels;
    unsigned      meta {};

    static auto make(unsigned count, Workspace& work) -> JxlResult<Planes> {
        return Ok(Planes { rstd_try(work.make<Plane>(usize(count))) });
    }

    auto equal(unsigned first, unsigned count) const noexcept -> bool {
        if (! count || usize(first) >= channels.len() ||
            usize(count) > channels.len() - usize(first))
            return false;
        if (first < meta && first + count > meta) return false;
        const auto& base = channels[usize(first)];
        for (unsigned i = 1; i < count; ++i) {
            if (! channels[usize(first + i)].same_layout(base)) return false;
        }
        return true;
    }

    auto insert(unsigned first, unsigned count, Workspace& work) -> JxlResult<empty> {
        const auto old = channels.len();
        if (usize(first) > old) return Err(Error::InvalidData());
        const auto size = old + usize(count);
        if (size > usize(65536)) return Err(Error::LimitExceeded());
        if (size > channels.capacity()) {
            const auto target = rstd::cmp::max(size, rstd::min(old * usize(2), usize(65536)));
            rstd_try(work.grow(channels, target - old));
        }
        channels.resize_with(size, [] {
            return Plane {};
        });
        for (auto i = old; i > usize(first);) {
            --i;
            rstd::mem::swap(channels[i], channels[i + usize(count)]);
        }
        return Ok(empty {});
    }

    void erase(unsigned first, unsigned count) {
        const auto size = channels.len() - usize(count);
        for (usize i(first); i < size; ++i) channels[i] = rstd::move(channels[i + usize(count)]);
        channels.truncate(size);
    }
};
} // namespace lijxl
