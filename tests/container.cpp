#include <rstd/test/gtest.hpp>
import lijxl;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace
{
using File                = lijxl::Container;
using Edit                = lijxl::BoxEdit;
using Action              = Edit::Action;
constexpr auto header     = "\x00\x00\x00\x0cJXL \x0d\x0a\x87\x0a\x00\x00\x00\x14"
                            "ftypjxl \x00\x00\x00\x00jxl "_bytes;
constexpr auto rgb        = "\xff\x0a\x08\x40\x10\x09\x08\x04\x01\x00\x80\x00\x4b\x18\x8b\x15"
                            "\x0a\x1d\x83\xf3\x4e\x93\x5c\xff\x05\xc2\x00\xf0\xc0\xf7\x40\x53"
                            "\x76\xa5\x5a\xfb\x4d\x41\x52\x6b\x92\xa1\x28\x03"_bytes;
constexpr auto tiff       = "II\x2a\x00\x08\x00\x00\x00\x01\x00\x12\x01\x03\x00\x01\x00"
                            "\x00\x00\x06\x00\x00\x00\x00\x00\x00\x00"_bytes;
constexpr auto compressed = "xml \x0f\x02\x80hello\x03"_bytes;
constexpr auto xmp        = "<x:xmpmeta>container metadata</x:xmpmeta>"_bytes;
constexpr auto xmp_brob   = "xml \x1f\x28\x00\x00\x44\x27\x47\x7a\xb0\x7b\xfb\x32\x0b\x82\x5a\x8b"
                            "\x0e\x1b\x70\xe0\x10\x47\x92\x4e\x72\x0b\xd6\xb9\x1a\x39\x3c\x57"
                            "\x68\x98\xc3\x61\xf5\xd6\x03\x0a\x97\x13\x0d"_bytes;

void append(Vec<u8>& file, slice<u8> type, slice<u8> payload) {
    file.extend_from_slice((payload.len() + 8_usize).as_cast<u32>().to_be_bytes().as_slice());
    file.extend_from_slice(type);
    file.extend_from_slice(payload);
}

void part(Vec<u8>& file, u32 marker, slice<u8> payload) {
    file.extend_from_slice((payload.len() + 12_usize).as_cast<u32>().to_be_bytes().as_slice());
    file.extend_from_slice("jxlp"_bytes);
    file.extend_from_slice(marker.to_be_bytes().as_slice());
    file.extend_from_slice(payload);
}

auto reversed() -> Vec<u8> {
    Vec<u8> file;
    file.extend_from_slice(header);
    file[27_usize] = 1_u8;
    append(file, "jxll"_bytes, "\x0a"_bytes);
    part(file, 0x80000002_u32, rgb.subslice(7_usize, rgb.len() - 7_usize));
    file.extend_from_slice("\x00\x00\x00\x01test\x00\x00\x00\x00\x00\x00\x00\x13xyz"_bytes);
    part(file, 0_u32, rgb.subslice(0_usize, 3_usize));
    append(file, "xml "_bytes, "meta"_bytes);
    part(file, 1_u32, rgb.subslice(3_usize, 4_usize));
    return file;
}

auto with_metadata(slice<u8> type, slice<u8> payload) -> Vec<u8> {
    Vec<u8> file;
    file.extend_from_slice(header);
    append(file, type, payload);
    append(file, "jxlc"_bytes, rgb);
    return file;
}
} // namespace

TEST(JxlContainer, ReassemblesByCounterAndKeepsPhysicalOrder) {
    auto file  = reversed();
    auto index = File::open_reader(rstd::io::Cursor(file.as_slice())).unwrap();
    file.clear();
    EXPECT_EQ(index.codestream(), rgb);
    EXPECT_EQ(index.version(), 1_u32);
    EXPECT_EQ(index.level(), 10_u8);
    auto boxes = index.boxes();
    ASSERT_EQ(boxes.len(), 8_usize);
    EXPECT_EQ(boxes[0_usize].type, "JXL "_bytes);
    EXPECT_EQ(boxes[3_usize].offset, 41_usize);
    EXPECT_EQ(*boxes[3_usize].part_index, 2_u32);
    EXPECT_TRUE(boxes[3_usize].last_part);
    EXPECT_EQ(boxes[4_usize].header_size, 16_usize);
    EXPECT_EQ(boxes[4_usize].size(), 19_usize);
    EXPECT_EQ(boxes[4_usize].payload, "xyz"_bytes);
    EXPECT_EQ(*boxes[5_usize].part_index, 0_u32);
    const auto address = index.codestream().as_raw_ptr();
    auto       decoder = lijxl::Decoder::open(rstd::move(index)).unwrap();
    EXPECT_TRUE(index.boxes().is_empty());
    EXPECT_TRUE(index.contents(0_usize).unwrap_err().is_InvalidState());
    EXPECT_TRUE(address == decoder.container().codestream().as_raw_ptr());
    EXPECT_EQ(decoder.container().contents(6_usize).unwrap(), "meta"_bytes);
    auto image    = rstd::move(decoder).decode().unwrap();
    auto original = lijxl::decode(rgb).unwrap();
    EXPECT_EQ(image.pixels.bytes(), original.pixels.bytes());
    EXPECT_TRUE(decoder.container().boxes().is_empty());
}

TEST(JxlContainer, RejectsWrongVersionDuplicatesMissingPartsAndContradictoryEnds) {
    auto file = reversed();
    EXPECT_TRUE(
        File::open(file.as_slice(), { .max_boxes = 7_usize }).unwrap_err().is_LimitExceeded());
    file[27_usize] = 0_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
    file[27_usize] = 2_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_Unsupported());
    file[27_usize] = 1_u8;
    file[52_usize] = 1_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
    file[52_usize] = 0xff_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
    file[52_usize] = 2_u8;
    file[49_usize] = 0_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_UnexpectedEof());
    file[49_usize]             = 0x80_u8;
    file[file.len() - 8_usize] = 0x80_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
    file[file.len() - 8_usize] = 0_u8;
    append(file, "jxlc"_bytes, rgb);
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
}

TEST(JxlContainer, RewritesOnlyMetadataAndPreservesExtendedHeadersAndFragments) {
    auto file  = reversed();
    auto index = File::open(file.as_slice()).unwrap();
    auto copy  = index.rewrite({}).unwrap();
    EXPECT_EQ(copy.as_slice(), file.as_slice());
    array<Edit, 3> edits { Edit { Action::InsertBefore, 3_usize, "xml "_bytes, xmp },
                           Edit { Action::Replace, 6_usize, "jumb"_bytes, "updated"_bytes },
                           Edit { Action::InsertBefore, 8_usize, "test"_bytes, "end"_bytes } };
    auto           bytes = index.rewrite(edits.as_slice()).unwrap();
    EXPECT_TRUE(
        index.rewrite(edits.as_slice(), bytes.len() - 1_usize).unwrap_err().is_LimitExceeded());
    auto changed = File::from_bytes(rstd::move(bytes)).unwrap();
    EXPECT_EQ(changed.codestream(), rgb);
    ASSERT_EQ(changed.boxes().len(), 10_usize);
    EXPECT_EQ(changed.boxes()[3_usize].payload, xmp);
    EXPECT_EQ(changed.boxes()[5_usize].payload, "xyz"_bytes);
    EXPECT_EQ(changed.boxes()[5_usize].header_size, 16_usize);
    EXPECT_EQ(changed.boxes()[7_usize].type, "jumb"_bytes);
    EXPECT_EQ(changed.boxes()[7_usize].payload, "updated"_bytes);
    EXPECT_EQ(changed.boxes()[9_usize].payload, "end"_bytes);
    array<Edit, 3> undo { Edit { Action::Remove, 3_usize },
                          Edit { Action::Replace, 7_usize, "xml "_bytes, "meta"_bytes },
                          Edit { Action::Remove, 9_usize } };
    auto           restored = changed.rewrite(undo.as_slice()).unwrap();
    EXPECT_EQ(restored.as_slice(), file.as_slice());
    for (const auto& edit : { Edit { Action::Remove, 3_usize },
                              Edit { Action::Replace, 2_usize, "xml "_bytes, xmp },
                              Edit { Action::InsertBefore, 2_usize, "xml "_bytes, xmp },
                              Edit { Action::InsertBefore, 3_usize, "jxlc"_bytes, rgb },
                              Edit { Action::Replace, 4_usize, "abc"_bytes, xmp },
                              Edit { Action::Remove, 8_usize } }) {
        const array<Edit, 1> bad { edit };
        EXPECT_TRUE(index.rewrite(bad.as_slice()).unwrap_err().is_InvalidData());
    }
}

TEST(JxlContainer, AddsMetadataToNakedCodestreamAndBoundsAnOpenEndedBox) {
    auto raw = File::open(rgb).unwrap();
    EXPECT_TRUE(raw.boxes().is_empty());
    EXPECT_TRUE(raw.codestream().as_raw_ptr() == rgb.as_raw_ptr());
    auto copy = raw.rewrite({}).unwrap();
    EXPECT_EQ(copy.as_slice(), rgb);
    array<Edit, 1> edits { Edit { Action::InsertBefore, 0_usize, "xml "_bytes, xmp } };
    auto           index = File::from_bytes(raw.rewrite(edits.as_slice()).unwrap()).unwrap();
    EXPECT_EQ(index.boxes()[2_usize].payload, xmp);
    EXPECT_EQ(index.codestream(), rgb);
    Vec<u8> file;
    file.extend_from_slice(header);
    file.extend_from_slice("\x00\x00\x00\x00jxlc"_bytes);
    file.extend_from_slice(rgb);
    auto open = File::open(file.as_slice()).unwrap();
    ASSERT_TRUE(open.boxes()[2_usize].extends_to_end);
    edits[0_usize].index = 3_usize;
    auto finite          = File::from_bytes(open.rewrite(edits.as_slice()).unwrap()).unwrap();
    EXPECT_FALSE(finite.boxes()[2_usize].extends_to_end);
    EXPECT_EQ(finite.contents(3_usize).unwrap(), xmp);
    EXPECT_EQ(finite.codestream(), rgb);
}

TEST(JxlContainer, CollectsMetadataAcrossBoxesAndReusesBrotliContents) {
    using limediameta::PacketKind;
    auto metadata = limediameta::Metadata::collect().unwrap();
    {
        auto file = with_metadata("brob"_bytes, xmp_brob);
        auto exif = lijxl::encode_exif(tiff, "Exif\0\0"_bytes).unwrap();
        append(file, "Exif"_bytes, exif.as_slice());
        lijxl::GainMap map;
        auto           params = limediameta::GainMapMetadata {}.serialize().unwrap();
        map.metadata          = params.as_slice();
        map.codestream        = rgb;
        auto gain             = map.serialize().unwrap();
        append(file, "jhgm"_bytes, gain.as_slice());
        append(file, "brob"_bytes, compressed);
        auto decoder = lijxl::Decoder::stream({ .max_total_decompressed_bytes = xmp.len() + 5_usize,
                                                .metadata                     = metadata })
                           .unwrap();
        for (usize i {}; i < file.len(); ++i) {
            decoder.feed(file.as_slice().subslice(i, 1_usize)).unwrap();
            for (;;) {
                auto kind = decoder.process().unwrap().kind;
                if (kind == lijxl::EventKind::NeedInput) break;
                ASSERT_FALSE(kind == lijxl::EventKind::Done);
            }
        }
        decoder.close_input().unwrap();
        EXPECT_TRUE(decoder.process().unwrap().kind == lijxl::EventKind::Done);
        EXPECT_EQ(decoder.container().contents(2_usize).unwrap(), xmp);
        EXPECT_EQ(decoder.container().contents(6_usize).unwrap(), "hello"_bytes);
        EXPECT_EQ(metadata.bytes(PacketKind::GainMap).unwrap(), params.as_slice());
    }
    EXPECT_EQ(metadata.bytes(PacketKind::Xmp).unwrap(), xmp);
    auto decoded_exif = metadata.exif().unwrap().unwrap();
    EXPECT_EQ(decoded_exif.bytes(), tiff);
    EXPECT_EQ(metadata.gain_map().unwrap().unwrap().channel_count(), 1_usize);
}

TEST(JxlContainer, CachesBrotliContentsWithinSingleAndCumulativeLimits) {
    auto file = with_metadata("brob"_bytes, xmp_brob);
    append(file, "brob"_bytes, compressed);
    auto        index = File::open(file.as_slice(),
                                   { .max_decompressed_box_bytes   = xmp.len(),
                                     .max_total_decompressed_bytes = xmp.len() + 4_usize })
                            .unwrap();
    const auto& box   = index.boxes()[2_usize];
    EXPECT_TRUE(box.compressed());
    EXPECT_EQ(box.type, "brob"_bytes);
    EXPECT_EQ(box.decoded_type, "xml "_bytes);
    EXPECT_EQ(box.payload, xmp_brob);
    auto decoded = index.contents(2_usize).unwrap();
    EXPECT_EQ(decoded, xmp);
    auto decoder = lijxl::Decoder::open(rstd::move(index)).unwrap();
    EXPECT_TRUE(decoded.as_raw_ptr() ==
                decoder.container().contents(2_usize).unwrap().as_raw_ptr());
    EXPECT_TRUE(decoder.container().contents(4_usize).unwrap_err().is_LimitExceeded());
    EXPECT_TRUE(decoder.next_frame().unwrap().is_some());
    auto single = File::open(file.as_slice(),
                             { .max_decompressed_box_bytes   = 5_usize,
                               .max_total_decompressed_bytes = 5_usize })
                      .unwrap();
    EXPECT_TRUE(single.contents(2_usize).unwrap_err().is_LimitExceeded());
    EXPECT_EQ(single.contents(4_usize).unwrap(), "hello"_bytes);
    EXPECT_TRUE(single.contents(5_usize).unwrap_err().is_InvalidData());
    EXPECT_EQ(single.contents(3_usize).unwrap(), rgb);
    array<Edit, 1> replace { Edit { Action::Replace, 4_usize, "xml "_bytes, "new"_bytes } };
    auto           updated = File::from_bytes(single.rewrite(replace.as_slice()).unwrap()).unwrap();
    EXPECT_EQ(updated.boxes()[2_usize].payload, xmp_brob);
    EXPECT_EQ(updated.contents(2_usize).unwrap(), xmp);
    EXPECT_EQ(updated.contents(4_usize).unwrap(), "new"_bytes);
}

TEST(JxlContainer, KeepsBadCompressedDataConfinedToItsOwnPayload) {
    for (auto invalid :
         { "abc"_bytes, "brob"_bytes, "jxlc"_bytes, "jxlp"_bytes, "jbrd"_bytes, "ftyp"_bytes }) {
        auto file = with_metadata("brob"_bytes, invalid);
        EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
    }
    auto file =
        with_metadata("brob"_bytes, compressed.subslice(0_usize, compressed.len() - 1_usize));
    append(file, "brob"_bytes, "xml \x0f\x02\x80hello\x03\x00"_bytes);
    auto index = File::open(file.as_slice()).unwrap();
    EXPECT_TRUE(index.contents(2_usize).unwrap_err().is_UnexpectedEof());
    EXPECT_TRUE(index.contents(4_usize).unwrap_err().is_InvalidData());
    auto copy = index.rewrite({}).unwrap();
    EXPECT_EQ(copy.as_slice(), file.as_slice());
    auto decoded = lijxl::Decoder::open(rstd::move(index)).unwrap();
    EXPECT_TRUE(decoded.next_frame().unwrap().is_some());
}

TEST(JxlContainer, DefersBrotliStorageAndReleasesTheCacheWithTheDecoder) {
    using rstd::alloc::BudgetAllocator;
    using rstd::alloc::SharedAllocator;
    // The index fits in 2 KiB, but the box expands to 8193 bytes.
    auto large   = with_metadata("brob"_bytes,
                                 "test\x1f\x00\x20\xf8\x27\x00\xe2\xb1\x40\x40\xf7\x02\x00"_bytes);
    auto limited = File::open(large.as_slice(), { .max_working_bytes = 2048_usize }).unwrap();
    EXPECT_EQ(limited.codestream(), rgb);
    EXPECT_TRUE(limited.contents(2_usize).unwrap_err().is_LimitExceeded());
    auto file   = with_metadata("brob"_bytes, xmp_brob);
    auto budget = BudgetAllocator<>::try_make(usize(1024 * 1024)).unwrap();
    auto output = BudgetAllocator<>::try_make(1_usize).unwrap();
    {
        auto index =
            File::open(file.as_slice(), {}, SharedAllocator::make(budget.clone())).unwrap();
        auto before = budget.statistics().live_bytes;
        EXPECT_EQ(index.contents(2_usize).unwrap(), xmp);
        EXPECT_TRUE(budget.statistics().live_bytes > before);
        EXPECT_TRUE(index.rewrite({}, file.len(), SharedAllocator::make(output.clone()))
                        .unwrap_err()
                        .is_Allocation());
        auto decoder = lijxl::Decoder::open(rstd::move(index)).unwrap();
        auto cached  = budget.statistics().live_bytes;
        EXPECT_EQ(decoder.container().contents(2_usize).unwrap(), xmp);
        EXPECT_EQ(budget.statistics().live_bytes, cached);
    }
    EXPECT_EQ(budget.statistics().live_bytes, 0_usize);
    EXPECT_EQ(output.statistics().live_bytes, 0_usize);
}

TEST(JxlContainer, PreservesExifPreambleAndOnlyChangesTheSelectedOccurrence) {
    const auto preamble = "Exif\0\0"_bytes;
    auto       data     = lijxl::encode_exif(tiff, preamble).unwrap();
    EXPECT_EQ(data.as_slice().subslice(0_usize, 4_usize), "\x00\x00\x00\x06"_bytes);
    auto file = with_metadata("Exif"_bytes, data.as_slice());
    append(file, "Exif"_bytes, data.as_slice());
    auto source = File::open(file.as_slice()).unwrap();
    auto exif   = source.exif(2_usize).unwrap();
    EXPECT_EQ(exif.prefix, preamble);
    EXPECT_EQ(exif.exif.bytes(), tiff);
    EXPECT_EQ(*exif.exif.orientation(), 6_u16);
    EXPECT_TRUE(source.exif(3_usize).unwrap_err().is_InvalidData());
    const limediameta::Limits limits { .max_entries = 0_usize };
    EXPECT_TRUE(source.exif(2_usize, limits).unwrap_err().is_LimitExceeded());
    auto           updated = exif.exif.with_orientation(3_u16).unwrap();
    auto           payload = lijxl::encode_exif(updated.as_slice(), exif.prefix).unwrap();
    array<Edit, 1> edits { Edit { Action::Replace, 2_usize, "Exif"_bytes, payload.as_slice() } };
    auto           changed = File::from_bytes(source.rewrite(edits.as_slice()).unwrap()).unwrap();
    auto           first   = changed.exif(2_usize).unwrap();
    auto           second  = changed.exif(4_usize).unwrap();
    EXPECT_EQ(first.prefix, preamble);
    EXPECT_EQ(*first.exif.orientation(), 3_u16);
    EXPECT_EQ(*second.exif.orientation(), 6_u16);
    EXPECT_EQ(changed.contents(4_usize).unwrap(), data.as_slice());
    auto decoder = lijxl::Decoder::open(rstd::move(changed)).unwrap();
    EXPECT_EQ(decoder.info().source_orientation, 1_u8);
    EXPECT_EQ(decoder.info().width, 3_u32);
    EXPECT_TRUE(decoder.next_frame().unwrap().is_some());
}

TEST(JxlContainer, ChecksExifOffsetsAndBoxLengthsBeforeAccess) {
    EXPECT_TRUE(lijxl::encode_exif(tiff, {}, tiff.len() + 3_usize).unwrap_err().is_LimitExceeded());
    for (auto invalid :
         { "\x00\x00"_bytes, "\xff\xff\xff\xffII"_bytes, "\x00\x00\x00\x03II"_bytes }) {
        auto file  = with_metadata("Exif"_bytes, invalid);
        auto index = File::open(file.as_slice()).unwrap();
        EXPECT_TRUE(index.exif(2_usize).unwrap_err().is_InvalidData());
        EXPECT_EQ(index.contents(2_usize).unwrap(), invalid);
    }
    Vec<u8> file;
    file.extend_from_slice(header);
    file.extend_from_slice("\x00\x00\x00\x01test\x00\x00\x00\x00\x00\x00\x00\x0f"_bytes);
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_InvalidData());
    file[40_usize] = 0xff_u8;
    EXPECT_TRUE(File::open(file.as_slice()).unwrap_err().is_UnexpectedEof());
}

TEST(JxlContainer, ExposesNestedGainImageIndependentlyOfTheMainImage) {
    lijxl::GainMap map;
    map.metadata   = "opaque"_bytes;
    map.codestream = rgb;
    auto data      = map.serialize().unwrap();
    auto file      = with_metadata("jhgm"_bytes, data.as_slice());
    auto source    = File::open(file.as_slice()).unwrap();
    auto gain      = source.gain_map(2_usize).unwrap();
    EXPECT_EQ(gain.metadata, "opaque"_bytes);
    EXPECT_EQ(gain.codestream, rgb);
    EXPECT_TRUE(source.gain_map(3_usize).unwrap_err().is_InvalidData());
    auto nested  = lijxl::decode(gain.codestream).unwrap();
    auto decoder = lijxl::Decoder::open(rstd::move(source)).unwrap();
    auto main    = decoder.next_frame().unwrap().unwrap();
    EXPECT_EQ(nested.pixels.bytes(), main.pixels.bytes());
}

TEST(JxlContainer, StreamsOrderedAndReversedFragmentsAndRebindsBoxViews) {
    Vec<u8> ordered;
    ordered.extend_from_slice(header);
    part(ordered, 0_u32, rgb.subslice(0_usize, 6_usize));
    append(ordered, "brob"_bytes, compressed);
    part(ordered, 0x80000001_u32, rgb.subslice(6_usize, rgb.len() - 6_usize));
    append(ordered, "xml "_bytes, xmp);
    auto    backwards = reversed();
    auto    whole     = with_metadata("xml "_bytes, xmp);
    Vec<u8> open;
    open.extend_from_slice(header);
    open.extend_from_slice("\x00\x00\x00\x00jxlc"_bytes);
    open.extend_from_slice(rgb);
    using Kind    = lijxl::EventKind;
    auto expected = lijxl::decode(rgb).unwrap();
    for (auto input :
         { ordered.as_slice(), backwards.as_slice(), whole.as_slice(), open.as_slice() }) {
        auto     decoder = lijxl::Decoder::stream().unwrap();
        unsigned basic = 0, frames = 0;
        for (usize i {}; i < input.len(); ++i) {
            decoder.feed(input.subslice(i, 1_usize)).unwrap();
            for (;;) {
                auto event = decoder.process().unwrap();
                if (event.kind == Kind::NeedInput) break;
                ASSERT_FALSE(event.kind == Kind::Done);
                if (event.kind == Kind::BasicInfo) ++basic;
                if (event.kind == Kind::Frame) {
                    ++frames;
                    EXPECT_EQ(event.frame->pixels.bytes(), expected.pixels.bytes());
                }
            }
        }
        EXPECT_EQ(basic, 1u);
        EXPECT_EQ(frames, 1u);
        decoder.close_input().unwrap();
        EXPECT_TRUE(decoder.process().unwrap().kind == Kind::Done);
        auto file = File::open(input).unwrap();
        EXPECT_EQ(decoder.container().codestream(), rgb);
        EXPECT_EQ(decoder.container().boxes().len(), file.boxes().len());
        for (usize i {}; i < file.boxes().len(); ++i) {
            EXPECT_EQ(decoder.container().boxes()[i].type, file.boxes()[i].type);
            EXPECT_EQ(decoder.container().contents(i).unwrap(), file.contents(i).unwrap());
        }
    }
}
