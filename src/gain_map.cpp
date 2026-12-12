module;
#include <rstd/macro.hpp>
module lijxl;
import :common;
import :icc;

using namespace rstd::prelude;

namespace lijxl
{
namespace
{
auto check_codestream(slice<u8> bytes) -> JxlResult<empty> {
    if (bytes.len() > u32::MAX.as_cast<usize>()) return Err(Error::LimitExceeded());
    if (bytes.len() < codestream_signature.len()) return Err(Error::UnexpectedEof());
    if (bytes.subslice(usize(), codestream_signature.len()) != codestream_signature)
        return Err(Error::InvalidData());
    return Ok(empty {});
}
} // namespace

auto GainMap::parse(slice<u8> payload) -> JxlResult<GainMap> {
    const auto take = [&](usize count) -> JxlResult<slice<u8>> {
        if (count > payload.len()) return Err(Error::UnexpectedEof());
        const auto result = payload.subslice(usize(), count);
        payload           = payload.subslice(count, payload.len() - count);
        return Ok(result);
    };
    GainMap map;
    map.version = rstd_try(take(usize(1)))[usize()];
    if (map.version != u8()) return Err(Error::Unsupported());
    const auto length = rstd_try(take(usize(2)));
    map.metadata =
        rstd_try(take(u16::from_be_bytes({ length[usize()], length[usize(1)] }).as_cast<usize>()));
    const auto color_size = rstd_try(take(usize(1)))[usize()].as_cast<usize>();
    const auto encoded    = rstd_try(take(color_size));
    const auto size       = rstd_try(take(usize(4)));
    const auto icc_size =
        u32::from_be_bytes({ size[usize()], size[usize(1)], size[usize(2)], size[usize(3)] });
    map.compressed_icc = rstd_try(take(icc_size.as_cast<usize>()));
    map.codestream     = payload;
    rstd_try(check_codestream(map.codestream));
    if (! encoded.is_empty()) {
        Bits   bits(encoded);
        Header header;
        rstd_try(read_color_encoding(bits, header));
        rstd_try(bits.align());
        if (bits.remaining() != usize()) return Err(Error::InvalidData());
        header.transfer_function = header.original_color.transfer_function;
        header.gamma             = header.original_color.gamma;
        if (header.transfer_function == TransferFunction::Icc) {
            if (map.compressed_icc.is_empty()) return Err(Error::InvalidData());
        } else if (header.transfer_curve().is_none())
            return Err(Error::InvalidData());
        map.color           = Some(GainMapColor(header.original_color, header.grayscale));
        map.color->encoded_ = encoded;
    }
    return Ok(map);
}

auto GainMap::alternate_icc(DecodeLimits limits, SharedAllocator allocator) const
    -> JxlResult<Option<licolor::icc::Profile>> {
    if (compressed_icc.is_empty()) return Ok(Option<licolor::icc::Profile> {});
    if (compressed_icc.len() > limits.max_input_bytes ||
        compressed_icc.len() > usize::MAX / usize(8))
        return Err(Error::LimitExceeded());
    auto work = rstd_try(Workspace::create(limits.max_working_bytes, rstd::move(allocator)));
    Bits bits(compressed_icc);
    auto profile = rstd_try(read_icc_profile(bits, work, limits.max_icc_bytes));
    rstd_try(bits.align());
    if (bits.remaining() != usize()) return Err(Error::InvalidData());
    return Ok(Some(rstd::move(profile)));
}

auto GainMap::serialize(usize max_output_bytes, SharedAllocator allocator) const
    -> JxlResult<EncodedImage> {
    if (version != u8()) return Err(Error::Unsupported());
    if (metadata.len() > u16::MAX.as_cast<usize>() ||
        compressed_icc.len() > u32::MAX.as_cast<usize>())
        return Err(Error::LimitExceeded());
    rstd_try(check_codestream(codestream));
    usize total {};
    for (const auto length : { usize(8), metadata.len(), compressed_icc.len(), codestream.len() }) {
        if (length > max_output_bytes - total) return Err(Error::LimitExceeded());
        total += length;
    }
    EncodedImage storage;
    slice<u8>    encoded;
    if (color.is_some()) {
        if (color->description().transfer_function == TransferFunction::Icc &&
            compressed_icc.is_empty())
            return Err(Error::InvalidData());
        encoded = color->encoded_bytes();
        if (encoded.is_empty()) {
            storage = rstd_try(
                encode_color_encoding(*color, max_output_bytes - total, allocator.clone()));
            encoded = storage.as_slice();
        }
        if (encoded.len() > max_output_bytes - total) return Err(Error::LimitExceeded());
        total += encoded.len();
    }
    EncodedImage result(rstd::move(allocator));
    if (result.try_reserve_exact(total).is_err()) return Err(Error::Allocation());
    result.push(u8(version));
    result.extend_from_slice(metadata.len().as_cast<u16>().to_be_bytes().as_slice());
    result.extend_from_slice(metadata);
    result.push(encoded.len().as_cast<u8>());
    result.extend_from_slice(encoded);
    result.extend_from_slice(compressed_icc.len().as_cast<u32>().to_be_bytes().as_slice());
    result.extend_from_slice(compressed_icc);
    result.extend_from_slice(codestream);
    return Ok(rstd::move(result));
}
} // namespace lijxl
