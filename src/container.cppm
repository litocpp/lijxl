module lijxl:container;
import lijxl;
import :common;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
auto validate_metadata_box(slice<u8> type, slice<u8> payload) -> JxlResult<empty>;

struct ContainerState {
    Workspace                            work;
    SharedAllocator                      upstream;
    DecodeLimits                         limits;
    EncodedImage                         storage;
    slice<u8>                            input;
    Buffer<BoxInfo>                      boxes;
    EncodedImage                         joined {};
    slice<u8>                            stream {};
    u32                                  version {};
    u8                                   level { 5 };
    mutable Buffer<Option<EncodedImage>> expanded {};
    mutable usize                        expanded_bytes {};

    usize cursor {}, parts {}, part_bytes {}, expected_parts {}, stream_offset {};
    bool  full {}, unordered {}, assembled {}, streaming {};

    auto append(slice<u8> bytes) -> JxlResult<empty>;
    auto scan(bool closed = true) -> JxlResult<empty>;
    auto contents(usize index) const -> JxlResult<slice<u8>>;
    auto collect_metadata(usize index) const -> JxlResult<empty>;
    auto publish_part(const BoxInfo& box) -> JxlResult<empty>;
    auto assemble(usize count, usize size) -> JxlResult<empty>;
};

constexpr auto file_type_box = "\x00\x00\x00\x14"
                               "ftypjxl \x00\x00\x00\x00jxl "_bytes;
constexpr auto level_ten_box = "\x00\x00\x00\x09jxll\x0a"_bytes;

auto prefix_size(bool level10) -> usize {
    return container_signature.len() + file_type_box.len() +
           (level10 ? level_ten_box.len() : usize());
}

void write_container_prefix(EncodedImage& bytes, bool level10) {
    bytes.extend_from_slice(container_signature);
    bytes.extend_from_slice(file_type_box);
    if (level10) bytes.extend_from_slice(level_ten_box);
}

auto box_header_size(usize payload) -> usize {
    return payload > usize(0xffffffffu - 8u) ? usize(16) : usize(8);
}

void write_box_header(EncodedImage& bytes, slice<u8> type, usize payload) {
    const auto header   = box_header_size(payload);
    const auto size     = header + payload;
    const bool extended = header == usize(16);
    bytes.extend_from_slice((extended ? u32(1) : size.as_cast<u32>()).to_be_bytes().as_slice());
    bytes.extend_from_slice(type);
    if (extended) bytes.extend_from_slice(size.as_cast<u64>().to_be_bytes().as_slice());
}
} // namespace lijxl
