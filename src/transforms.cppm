module;
#include <rstd/macro.hpp>
module lijxl:transforms;
import lijxl;
import :common;
import :predict;
import :planes;
import :palette;
import :squeeze;

using namespace rstd::prelude;

namespace lijxl
{
struct ColorTransform {
    unsigned first {}, rct {};

    auto undo(Planes& planes) const -> JxlResult<empty> {
        if (! planes.equal(first, 3)) return Err(Error::InvalidData());
        auto&      channels = planes.channels;
        auto&      a        = channels[usize(first)].samples;
        auto&      b        = channels[usize(first + 1)].samples;
        auto&      c        = channels[usize(first + 2)].samples;
        const auto type     = rct % 7;
        const auto order    = rct / 7;
        if (type) {
            for (usize i {}; i < a.len(); ++i) {
                const Wide y = a[i], u = b[i], v = c[i];
                if (type == 6) {
                    const auto middle = static_cast<int>(y - (v >> 1));
                    const auto blue   = static_cast<int>(middle - (u >> 1));
                    a[i]              = static_cast<int>(blue + u);
                    b[i]              = static_cast<int>(middle + v);
                    c[i]              = blue;
                } else {
                    if (type & 1) c[i] = static_cast<int>(v + y);
                    if (type / 2 == 1) b[i] = static_cast<int>(u + y);
                    if (type / 2 == 2)
                        b[i] = static_cast<int>(u + (static_cast<int>(y + c[i]) >> 1));
                }
            }
        }
        if (order) {
            array<Buffer<int>, 3> result {};
            result[usize(order % 3)]                   = rstd::move(a);
            result[usize((order + 1 + order / 3) % 3)] = rstd::move(b);
            result[usize((order + 2 - order / 3) % 3)] = rstd::move(c);
            for (unsigned i = 0; i < 3; ++i)
                channels[usize(first + i)].samples = rstd::move(result[usize(i)]);
        }
        return Ok(empty {});
    }
};

struct Transform {
    enum class Kind
    {
        Rct,
        Palette,
        Squeeze
    };
    Kind            kind {};
    ColorTransform  color;
    Palette         palette;
    Buffer<Squeeze> squeezes;

    auto read(Bits& bits, Planes& planes, Workspace& work) -> JxlResult<empty> {
        const auto id = rstd_try(bits.read(2));
        if (id > 2) return Err(Error::InvalidData());
        kind = static_cast<Kind>(id);
        if (kind == Kind::Squeeze) {
            squeezes = rstd_try(read_squeeze(bits, planes, work));
        } else {
            const auto first = rstd_try(read_channel_index(bits));
            if (kind == Kind::Rct) {
                const auto type = rstd_try(bits.field({ 0, 6 }, { 2, 0 }, { 4, 2 }, { 6, 10 }));
                if (type >= 42 || ! planes.equal(first, 3)) return Err(Error::InvalidData());
                color = ColorTransform { first, type };
            } else {
                palette = rstd_try(Palette::read(bits, first, planes, work));
            }
        }
        return Ok(empty {});
    }
};

struct Group {
    bool              use_global {};
    PredictorConfig   config;
    Buffer<Transform> transforms;

    static auto read(Bits& bits, Planes& planes, Workspace& work) -> JxlResult<Group> {
        Group group;
        group.use_global = rstd_try(bits.read(1)) != 0;
        group.config     = rstd_try(PredictorConfig::read(bits));
        const auto count = rstd_try(bits.field({ 0, 0 }, { 0, 1 }, { 4, 2 }, { 8, 18 }));
        group.transforms = rstd_try(work.make<Transform>(usize(count)));
        for (auto& transform : group.transforms) rstd_try(transform.read(bits, planes, work));
        return Ok(rstd::move(group));
    }

    auto independent_tiles() const noexcept -> bool {
        for (const auto& t : transforms) {
            if (t.kind == Transform::Kind::Squeeze) return false;
            if (t.kind == Transform::Kind::Palette)
                return transforms.len() == usize(1) && t.palette.predictor == 0;
        }
        return true;
    }

    auto undo(Planes& planes, unsigned depth, Workspace& work) const -> JxlResult<empty> {
        for (auto i = transforms.len(); i > usize();) {
            const auto& t = transforms[--i];
            switch (t.kind) {
            case Transform::Kind::Rct: rstd_try(t.color.undo(planes)); break;
            case Transform::Kind::Palette:
                rstd_try(t.palette.undo(planes, config, depth, work));
                break;
            case Transform::Kind::Squeeze:
                rstd_try(undo_squeeze(t.squeezes.as_slice(), planes, work));
                break;
            }
        }
        if (planes.meta) return Err(Error::InvalidData());
        return Ok(empty {});
    }

    auto undo_tile(Planes& tile, const Planes& full, unsigned depth, Workspace& work) const
        -> JxlResult<empty> {
        if (full.meta)
            return transforms[usize()].palette.undo_tile(tile, full.channels[usize()], depth, work);
        return undo(tile, depth, work);
    }
};
} // namespace lijxl
