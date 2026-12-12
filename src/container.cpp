module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :container;
import licompto;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace lijxl
{
namespace
{
auto starts_with(slice<u8> bytes, slice<u8> prefix) noexcept -> bool {
    return bytes.len() >= prefix.len() && bytes.subslice(usize(), prefix.len()) == prefix;
}

auto be32(slice<u8> bytes, usize off = {}) -> u32 {
    return u32::from_be_bytes(
        { bytes[off], bytes[off + usize(1)], bytes[off + usize(2)], bytes[off + usize(3)] });
}

auto structural(slice<u8> type) -> bool {
    return starts_with(type, "jxl"_bytes) || starts_with(type, "JXL"_bytes) ||
           type == "jbrd"_bytes || type == "ftyp"_bytes;
}

auto underlying_type(slice<u8> type, slice<u8> payload) -> JxlResult<slice<u8>> {
    if (type != "brob"_bytes) return Ok(type);
    if (payload.len() < usize(4)) return Err(Error::InvalidData());
    const auto decoded = payload.subslice(usize(), usize(4));
    if (decoded == "brob"_bytes || structural(decoded)) return Err(Error::InvalidData());
    return Ok(decoded);
}

auto next_box(slice<u8> bytes, usize offset, bool closed, bool& complete) -> JxlResult<BoxInfo> {
    if (bytes.len() < usize(8)) return Err(Error::UnexpectedEof());
    const auto     type   = bytes.subslice(usize(4), usize(4));
    rstd::uint64_t size   = be32(bytes).to_primitive();
    const bool     to_end = size == 0;
    usize          header(8);
    if (size == 1) {
        if (bytes.len() < usize(16)) return Err(Error::UnexpectedEof());
        size   = (rstd::uint64_t(be32(bytes, usize(8)).to_primitive()) << 32) |
                 be32(bytes, usize(12)).to_primitive();
        header = usize(16);
    } else if (to_end) {
        size = bytes.len().to_primitive();
    }
    if (size < header.to_primitive()) return Err(Error::InvalidData());
    complete = size <= bytes.len().to_primitive() && (! to_end || closed);
    if (! complete) {
        if (closed) return Err(Error::UnexpectedEof());
        size = bytes.len().to_primitive();
    }
    const auto payload = bytes.subslice(header, usize(static_cast<rstd::size_t>(size)) - header);
    return Ok(BoxInfo { type,
                        complete ? rstd_try(underlying_type(type, payload)) : type,
                        payload,
                        offset,
                        header,
                        to_end });
}

auto file_version(const BoxInfo& box) -> JxlResult<u32> {
    const auto brands = box.payload;
    if (box.type != "ftyp"_bytes || brands.len() < usize(12) ||
        brands.len() % usize(4) != usize() || ! starts_with(brands, "jxl "_bytes))
        return Err(Error::InvalidData());
    const auto version = be32(brands, usize(4));
    if (version > u32(1)) return Err(Error::Unsupported());
    for (usize i(8); i < brands.len(); i += usize(4))
        if (brands.subslice(i, usize(4)) == "jxl "_bytes) return Ok(version);
    return Err(Error::InvalidData());
}

struct ExifPayload {
    slice<u8> prefix, tiff;
};

auto split_exif(slice<u8> payload) -> JxlResult<ExifPayload> {
    if (payload.len() < usize(4)) return Err(Error::InvalidData());
    const auto offset = be32(payload).as_cast<usize>();
    if (offset > payload.len() - usize(4)) return Err(Error::InvalidData());
    return Ok(
        ExifPayload { payload.subslice(usize(4), offset),
                      payload.subslice(usize(4) + offset, payload.len() - usize(4) - offset) });
}

auto meta_error(limediameta::Error error) -> Error {
    switch (error) {
    case limediameta::Error::InvalidData: return Error::InvalidData();
    case limediameta::Error::UnexpectedEof: return Error::UnexpectedEof();
    case limediameta::Error::Unsupported: return Error::Unsupported();
    case limediameta::Error::LimitExceeded: return Error::LimitExceeded();
    case limediameta::Error::Allocation: return Error::Allocation();
    }
}
} // namespace

auto matches_signature(slice<u8> bytes) noexcept -> bool {
    return starts_with(bytes, codestream_signature) || starts_with(bytes, container_signature);
}

auto ContainerState::append(slice<u8> bytes) -> JxlResult<empty> {
    const auto limit = rstd::min(limits.max_input_bytes, usize::MAX / usize(8));
    if (bytes.len() > limit - storage.len()) return Err(Error::LimitExceeded());
    if (bytes.is_empty()) return Ok(empty {});
    const auto previous = storage.capacity();
    if (bytes.len() > previous - storage.len()) {
        const auto growth = rstd::min(limit - storage.len(), rstd::cmp::max(bytes.len(), previous));
        if (storage.try_reserve_exact(growth).is_err()) return Err(Error::Allocation());
    }
    storage.extend_from_slice(bytes);
    input = storage.as_slice();
    if (storage.capacity() != previous) {
        // Only offsets and lengths survive a reallocation of the retained input.
        for (auto& box : boxes) {
            box.type    = input.subslice(box.offset + usize(4), usize(4));
            box.payload = input.subslice(box.offset + box.header_size, box.payload.len());
            box.decoded_type =
                box.type == "brob"_bytes ? box.payload.subslice(usize(), usize(4)) : box.type;
        }
        if (joined.is_empty()) stream = input.subslice(stream_offset, stream.len());
    }
    return Ok(empty {});
}

auto ContainerState::publish_part(const BoxInfo& box) -> JxlResult<empty> {
    const auto bytes = box.payload.subslice(usize(4), box.payload.len() - usize(4));
    if (parts == usize()) {
        stream_offset = box.offset + box.header_size + usize(4);
        stream        = bytes;
        return Ok(empty {});
    }
    const auto total = part_bytes + bytes.len();
    if (total <= stream.len()) return Ok(empty {});
    if (joined.is_empty()) {
        joined = rstd_try(work.reserve<u8>(total));
        joined.extend_from_slice(stream);
    }
    if (total > joined.capacity()) {
        const auto need  = total - joined.len();
        const auto spare = work.available_bytes().saturating_sub(joined.len());
        rstd_try(work.grow(joined, rstd::cmp::max(need, rstd::min(joined.len(), spare))));
    }
    joined.extend_from_slice(bytes.subslice(joined.len() - part_bytes, total - joined.len()));
    stream = joined.as_slice();
    return Ok(empty {});
}

auto ContainerState::scan(bool closed) -> JxlResult<empty> {
    if (! storage.is_empty()) input = storage.as_slice();
    if (starts_with(input, codestream_signature)) {
        stream = input;
        return Ok(empty {});
    }
    if (! starts_with(input, container_signature)) {
        if (starts_with(container_signature, input) || starts_with(codestream_signature, input)) {
            if (! closed) return Ok(empty {});
            return Err(Error::UnexpectedEof());
        }
        return Err(Error::InvalidData());
    }

    while (cursor < input.len()) {
        const auto index = boxes.len();
        if (index >= limits.max_boxes) return Err(Error::LimitExceeded());
        bool complete {};
        auto parsed =
            next_box(input.subslice(cursor, input.len() - cursor), cursor, closed, complete);
        if (parsed.is_err()) {
            auto error = parsed.unwrap_err();
            if (! closed && error.is_UnexpectedEof()) break;
            return Err(rstd::move(error));
        }
        auto box = parsed.unwrap();
        if (index == usize(1)) {
            if (! complete) break;
            version = rstd_try(file_version(box));
        } else if (index > usize(1)) {
            if (box.type == "JXL "_bytes || box.type == "ftyp"_bytes)
                return Err(Error::InvalidData());
            if (box.type == "jxll"_bytes) {
                if (! complete) break;
                if (index != usize(2) || box.payload.len() != usize(1))
                    return Err(Error::InvalidData());
                level = box.payload[usize()];
                if (level != u8(5) && level != u8(10)) return Err(Error::Unsupported());
            } else if (box.type == "jxlc"_bytes) {
                if (full || parts != usize()) return Err(Error::InvalidData());
                full          = complete;
                stream_offset = cursor + box.header_size;
                stream        = box.payload;
            } else if (box.type == "jxlp"_bytes) {
                if (full || assembled) return Err(Error::InvalidData());
                if (box.payload.len() < usize(4)) {
                    if (! complete) break;
                    return Err(Error::InvalidData());
                }
                const auto marker = be32(box.payload);
                auto       id     = marker & u32(0x7fffffff);
                if (id.as_cast<usize>() != parts) {
                    if (version == u32()) return Err(Error::InvalidData());
                    unordered = true;
                }
                if (expected_parts != usize() && id.as_cast<usize>() >= expected_parts)
                    return Err(Error::InvalidData());
                if (streaming && ! unordered) rstd_try(publish_part(box));
                if (! complete) break;
                box.part_index = Some(id);
                box.last_part  = marker >= u32(0x80000000u);
                if (box.last_part) {
                    if (expected_parts != usize()) return Err(Error::InvalidData());
                    expected_parts = id.as_cast<usize>() + usize(1);
                }
                ++parts;
                part_bytes += box.payload.len() - usize(4);
            }
        }
        if (! complete) break;
        cursor += box.size();
        if (index == boxes.capacity()) {
            const auto growth =
                rstd::min(limits.max_boxes - index, rstd::cmp::max(index, usize(1)));
            rstd_try(work.grow(boxes, growth));
        }
        boxes.push(rstd::move(box));
        rstd_try(collect_metadata(index));
        if (streaming && parts != usize() && expected_parts == parts && ! assembled) {
            if (unordered) {
                joined = EncodedImage {};
                rstd_try(assemble(parts, part_bytes));
            }
            assembled = true;
        }
    }
    if (closed && ! full && ! assembled) rstd_try(assemble(parts, part_bytes));
    return Ok(empty {});
}

auto ContainerState::assemble(usize count, usize size) -> JxlResult<empty> {
    if (count == usize()) return Err(Error::UnexpectedEof());
    // Size the index from observed fragments, never from a declared counter.
    auto order = rstd_try(work.make<usize>(count));
    bool last  = false;
    for (usize i {}; i < boxes.len(); ++i) {
        const auto& box = boxes[i];
        if (box.part_index.is_none()) continue;
        const auto id = box.part_index->as_cast<usize>();
        if (id >= count || order[id] != usize()) return Err(Error::InvalidData());
        order[id] = i;
        if (box.last_part) {
            if (id + usize(1) != count) return Err(Error::InvalidData());
            last = true;
        }
    }
    if (! last) return Err(Error::UnexpectedEof());
    if (count > usize(1)) joined = rstd_try(work.reserve<u8>(size));
    for (const auto index : order) {
        const auto payload = boxes[index].payload;
        const auto part    = payload.subslice(usize(4), payload.len() - usize(4));
        if (count == usize(1))
            stream = part;
        else
            joined.extend_from_slice(part);
    }
    if (count > usize(1)) stream = joined.as_slice();
    return Ok(empty {});
}

Container::Container() noexcept = default;
Container::Container(Storage state) noexcept: state_(Some(rstd::move(state))) {
}
Container::Container(Container&& other) noexcept: state_(other.state_.take()) {
}
auto Container::operator=(Container&& other) noexcept -> Container& {
    if (this != &other) state_ = other.state_.take();
    return *this;
}
Container::~Container() = default;

auto Container::prepare(slice<u8>       input,
                        EncodedImage    storage,
                        DecodeLimits    limits,
                        SharedAllocator working,
                        bool            streaming) -> JxlResult<Container> {
    const auto size = storage.is_empty() ? input.len() : storage.len();
    if (size > limits.max_input_bytes || size > usize::MAX / usize(8))
        return Err(Error::LimitExceeded());
    auto            work = rstd_try(Workspace::create(limits.max_working_bytes, working.clone()));
    Buffer<BoxInfo> boxes(work.allocator());
    ContainerState  state { rstd::move(work),    working.clone(), limits,
                            rstd::move(storage), input,           rstd::move(boxes) };
    auto            result = Storage::try_make_in(rstd::move(working), rstd::move(state));
    if (result.is_err()) return Err(Error::Allocation());
    if (streaming) {
        (*result)->streaming = true;
        (*result)->storage   = EncodedImage((*result)->upstream.clone());
    } else
        rstd_try((*result)->scan());
    return Ok(Container(result.unwrap()));
}

auto Container::open(slice<u8> input, DecodeLimits limits, SharedAllocator working)
    -> JxlResult<Container> {
    return prepare(input, {}, limits, rstd::move(working));
}

auto Container::from_bytes(EncodedImage bytes, DecodeLimits limits, SharedAllocator working)
    -> JxlResult<Container> {
    return prepare({}, rstd::move(bytes), limits, rstd::move(working));
}

auto Container::boxes() const& noexcept -> slice<BoxInfo> {
    return state_.is_some() ? (*state_)->boxes.as_slice() : slice<BoxInfo> {};
}

auto Container::codestream() const& noexcept -> slice<u8> {
    return state_.is_some() ? (*state_)->stream : slice<u8> {};
}

auto Container::version() const noexcept -> u32 {
    return state_.is_some() ? (*state_)->version : u32();
}

auto Container::level() const noexcept -> u8 {
    return state_.is_some() ? (*state_)->level : u8();
}

auto Container::contents(usize index) const& -> JxlResult<slice<u8>> {
    if (state_.is_none()) return Err(Error::InvalidState());
    return (*state_)->contents(index);
}

auto ContainerState::contents(usize index) const -> JxlResult<slice<u8>> {
    if (index >= boxes.len()) return Err(Error::InvalidData());
    const auto& box = boxes[index];
    if (! box.compressed()) return Ok(box.payload);
    if (expanded.is_empty()) {
        expanded = rstd_try(work.make<Option<EncodedImage>>(boxes.len()));
    } else if (index >= expanded.len()) {
        // A streaming reader may have cached an earlier box before the index was complete.
        rstd_try(work.grow(expanded, boxes.len() - expanded.len()));
        expanded.resize_with(boxes.len(), [] {
            return Option<EncodedImage> {};
        });
    }
    auto& entry = expanded[index];
    if (entry.is_none()) {
        const auto remaining  = limits.max_total_decompressed_bytes - expanded_bytes;
        const auto max_output = rstd::min(work.available_bytes(),
                                          rstd::min(limits.max_decompressed_box_bytes, remaining));
        auto       decoded =
            licompto::decode_brotli(box.payload.subslice(usize(4), box.payload.len() - usize(4)),
                                    max_output,
                                    work.allocator());
        if (decoded.is_err()) {
            auto error = decoded.unwrap_err();
            if (error.is_LimitExceeded()) return Err(Error::LimitExceeded());
            if (error.is_Allocation()) return Err(Error::Allocation());
            if (error.is_UnexpectedEof()) return Err(Error::UnexpectedEof());
            return Err(Error::InvalidData());
        }
        expanded_bytes += decoded->len();
        entry = Some(decoded.unwrap());
    }
    return Ok(entry->as_slice());
}

auto ContainerState::collect_metadata(usize index) const -> JxlResult<empty> {
    using limediameta::PacketKind;
    const auto type = boxes[index].decoded_type;
    PacketKind kind;
    if (type == "Exif"_bytes)
        kind = PacketKind::Exif;
    else if (type == "xml "_bytes)
        kind = PacketKind::Xmp;
    else if (type == "jhgm"_bytes)
        kind = PacketKind::GainMap;
    else
        return Ok(empty {});
    if (! limits.metadata.wants(kind)) return Ok(empty {});

    auto data = rstd_try(contents(index));
    if (kind == PacketKind::Exif) data = rstd_try(split_exif(data)).tiff;
    if (kind == PacketKind::GainMap) data = rstd_try(GainMap::parse(data)).metadata;
    auto stored = limits.metadata.store(kind, data);
    if (stored.is_err()) return Err(meta_error(stored.unwrap_err()));
    return Ok(empty {});
}

auto Container::exif(usize index, limediameta::Limits limits) const& -> JxlResult<ExifBox> {
    if (state_.is_none()) return Err(Error::InvalidState());
    if (index >= boxes().len() || boxes()[index].decoded_type != "Exif"_bytes)
        return Err(Error::InvalidData());
    const auto payload = rstd_try(split_exif(rstd_try(contents(index))));
    auto       exif = limediameta::Exif::parse(payload.tiff, limits, (*state_)->work.allocator());
    if (exif.is_err()) return Err(meta_error(exif.unwrap_err()));
    return Ok(ExifBox { payload.prefix, exif.unwrap() });
}

auto Container::gain_map(usize index) const& -> JxlResult<GainMap> {
    if (state_.is_none()) return Err(Error::InvalidState());
    if (index >= boxes().len() || boxes()[index].decoded_type != "jhgm"_bytes)
        return Err(Error::InvalidData());
    return GainMap::parse(rstd_try(contents(index)));
}

auto validate_metadata_box(slice<u8> type, slice<u8> payload) -> JxlResult<empty> {
    if (type.len() != usize(4) || structural(type)) return Err(Error::InvalidData());
    rstd_try(underlying_type(type, payload));
    return Ok(empty {});
}

auto encode_exif(slice<u8>       tiff,
                 slice<u8>       prefix,
                 usize           max_output_bytes,
                 SharedAllocator allocator) -> JxlResult<EncodedImage> {
    if (prefix.len() > u32::MAX.as_cast<usize>() || max_output_bytes < usize(4) ||
        prefix.len() > max_output_bytes - usize(4) ||
        tiff.len() > max_output_bytes - usize(4) - prefix.len())
        return Err(Error::LimitExceeded());
    EncodedImage bytes(rstd::move(allocator));
    if (bytes.try_reserve_exact(usize(4) + prefix.len() + tiff.len()).is_err())
        return Err(Error::Allocation());
    bytes.extend_from_slice(prefix.len().as_cast<u32>().to_be_bytes().as_slice());
    bytes.extend_from_slice(prefix);
    bytes.extend_from_slice(tiff);
    return Ok(rstd::move(bytes));
}

namespace
{
struct BoxWriter {
    EncodedImage bytes;
    usize        limit;
    usize        size {};
    bool         writing {};

    auto account(usize amount) -> JxlResult<empty> {
        if (amount > limit - size) return Err(Error::LimitExceeded());
        size += amount;
        return Ok(empty {});
    }

    auto copy(slice<u8> original) -> JxlResult<empty> {
        rstd_try(account(original.len()));
        if (writing) bytes.extend_from_slice(original);
        return Ok(empty {});
    }

    auto put(slice<u8> type, slice<u8> payload) -> JxlResult<empty> {
        rstd_try(account(box_header_size(payload.len())));
        rstd_try(account(payload.len()));
        if (writing) {
            write_box_header(bytes, type, payload.len());
            bytes.extend_from_slice(payload);
        }
        return Ok(empty {});
    }

    auto metadata(const BoxEdit& edit) -> JxlResult<empty> {
        rstd_try(validate_metadata_box(edit.type, edit.payload));
        return put(edit.type, edit.payload);
    }

    auto emit(const ContainerState& file, slice<BoxEdit> edits) -> JxlResult<empty> {
        if (edits.is_empty()) return copy(file.input);
        const auto& boxes = file.boxes;
        if (boxes.is_empty()) {
            rstd_try(account(prefix_size(false)));
            if (writing) write_container_prefix(bytes, false);
        }
        const auto first = boxes.is_empty() ? usize()
                           : boxes.len() > usize(2) && boxes[usize(2)].type == "jxll"_bytes
                               ? usize(3)
                               : usize(2);
        using Action     = BoxEdit::Action;
        usize next {};
        for (usize i {}; i <= boxes.len(); ++i) {
            while (next < edits.len() && edits[next].index == i &&
                   edits[next].action == Action::InsertBefore) {
                if (i < first) return Err(Error::InvalidData());
                rstd_try(metadata(edits[next++]));
            }
            if (i == boxes.len()) break;
            const auto& box = boxes[i];
            if (next < edits.len() && edits[next].index == i) {
                if (structural(box.type)) return Err(Error::InvalidData());
                const auto& edit = edits[next++];
                if (edit.action == Action::Replace)
                    rstd_try(metadata(edit));
                else if (edit.action != Action::Remove)
                    return Err(Error::InvalidData());
            } else if (box.extends_to_end && next < edits.len()) {
                // Appending another box gives the previously unbounded box a finite end.
                rstd_try(put(box.type, box.payload));
            } else {
                rstd_try(copy(file.input.subslice(box.offset, box.size())));
            }
        }
        if (next != edits.len()) return Err(Error::InvalidData());
        if (boxes.is_empty()) rstd_try(put("jxlc"_bytes, file.stream));
        return Ok(empty {});
    }
};
} // namespace

auto Container::rewrite(slice<BoxEdit> edits, usize max_output_bytes, SharedAllocator output) const
    -> JxlResult<EncodedImage> {
    if (state_.is_none()) return Err(Error::InvalidState());
    const auto file = state_->deref();
    BoxWriter  writer { EncodedImage(rstd::move(output)), max_output_bytes };
    rstd_try(writer.emit(*file, edits));
    if (writer.bytes.try_reserve_exact(writer.size).is_err()) return Err(Error::Allocation());
    writer.writing = true;
    writer.size    = usize();
    rstd_try(writer.emit(*file, edits));
    return Ok(rstd::move(writer.bytes));
}
} // namespace lijxl
