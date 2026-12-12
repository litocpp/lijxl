module lijxl:dct;
import lijxl;

using namespace rstd::prelude;

namespace lijxl
{
struct Strategy {
    unsigned                  kind {};
    static constexpr unsigned count = 27;

    // Dimensions in units of 8x8 blocks, before any coefficient transposition.
    constexpr auto width() const noexcept -> unsigned {
        constexpr array<unsigned, count> widths { 1u, 1u, 1u, 1u,  2u, 4u,  1u,  2u,  1u,
                                                  4u, 2u, 4u, 1u,  1u, 1u,  1u,  1u,  1u,
                                                  8u, 4u, 8u, 16u, 8u, 16u, 32u, 16u, 32u };
        return widths[usize(kind)];
    }
    constexpr auto height() const noexcept -> unsigned {
        constexpr array<unsigned, count> heights { 1u, 1u, 1u, 1u,  2u,  4u, 2u,  1u,  4u,
                                                   1u, 4u, 2u, 1u,  1u,  1u, 1u,  1u,  1u,
                                                   8u, 8u, 4u, 16u, 16u, 8u, 32u, 32u, 16u };
        return heights[usize(kind)];
    }
    constexpr auto size() const noexcept -> unsigned { return width() * height() * 64; }
};
} // namespace lijxl
