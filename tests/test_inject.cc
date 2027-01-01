// Unit tests for JPEGCompressor::injectMetadata().
//
// Build and run with the Makefile in this directory:
//   make
//   ./test_inject
//   make check
//
// Uses the bundled doctest header (header-only, C++11):
//   https://github.com/doctest/doctest

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "JPEGCompressor.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

const size_t MAX_DATA_BYTES = 65533 - 14;

// Build a small but structurally valid baseline JPEG:
// SOI + JFIF APP0 (density 72x72, units 0) + COM (leading, must be skipped)
// + DQT + SOS + EOI.
std::vector<unsigned char> make_stream() {
    std::vector<unsigned char> b;
    auto P = [&](unsigned char v) { b.push_back(v); };
    auto W = [&](uint16_t v) {
        b.push_back((v >> 8) & 0xFF);
        b.push_back(v & 0xFF);
    };

    // SOI
    P(0xFF); P(0xD8);

    // JFIF APP0: len=16 (2 length bytes + 14 payload), "JFIF\0", v1.01,
    // units=0, x=72, y=72, thumbnail 0x0.
    P(0xFF); P(0xE0); W(16);
    {
        const char s[14] = {'J','F','I','F',0,1,1,0,0x00,0x48,0x00,0x48,0,0};
        b.insert(b.end(), s, s + 14);
    }

    // COM marker FFFE len=8 (2 length bytes + 6 payload) "hello\0"
    P(0xFF); P(0xFE); W(8);
    {
        const char s[6] = {'h','e','l','l','o','\0'};
        b.insert(b.end(), s, s + 6);
    }

    // DQT: FFDB len=67 (fake content)
    P(0xFF); P(0xDB); W(67);
    for (int i = 0; i < 65; ++i) P(0x11);

    // SOS: FFDA len=12 + some entropy
    P(0xFF); P(0xDA); W(12);
    for (int i = 0; i < 12; ++i) P(0x33);
    for (int i = 0; i < 50; ++i) P(0xAA);  // entropy data

    // EOI
    P(0xFF); P(0xD9);
    return b;
}

RawTile make_tile(const std::vector<unsigned char>& stream) {
    RawTile rt(0, 0, 0, 0, 256, 256, 3, 8);
    rt.allocate(stream.size());
    std::memcpy(rt.data, stream.data(), stream.size());
    rt.dataLength = stream.size();
    return rt;
}

// Mirror marker scan from JPEGCompressor (leading APPn/COM).
size_t insertion_pos(const unsigned char* data, size_t dlen) {
    size_t pos = 2;
    while (pos < dlen && data[pos] == 0xFF) {
        if (pos + 1 >= dlen) break;
        if (!((data[pos + 1] >= 0xE0 && data[pos + 1] <= 0xEF) ||
              data[pos + 1] == 0xFE)) break;
        if (pos + 3 >= dlen) break;
        const unsigned int mlen = (data[pos + 2] << 8) | data[pos + 3];
        if (mlen < 2 || mlen > dlen - pos - 2) break;
        pos += 2 + mlen;
    }
    return pos;
}

bool identical(const unsigned char* a, const unsigned char* b, size_t n) {
    return n == 0 || std::memcmp(a, b, n) == 0;
}

unsigned int read16(const unsigned char* p) {
    return (static_cast<unsigned int>(p[0]) << 8) | p[1];
}

bool is_marker(const unsigned char* p, unsigned char second) {
    return p[0] == 0xFF && p[1] == second;
}

}  // namespace


TEST_CASE("injectMetadata embeds EXIF, XMP, ICC and resolution") {
    const std::vector<unsigned char> stream = make_stream();
    const size_t pos = insertion_pos(stream.data(), stream.size());
    REQUIRE(pos == 30);

    std::string exif = "ExifData-";
    for (int i = 0; i < 2000; ++i) exif += static_cast<char>('A' + (i % 26));
    std::string xmp = "XmpData-";
    for (int i = 0; i < 1500; ++i) xmp += static_cast<char>('a' + (i % 26));
    std::string icc;
    for (int i = 0; i < 100000; ++i) icc += static_cast<char>(i);  // ~100KB => 2 ICC markers

    std::map<const std::string, const std::string> md;
    md.emplace("exif", exif);
    md.emplace("xmp", xmp);
    md.emplace("icc", icc);

    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedExifMetadata(true);
    jpeg.embedXMPMetadata(true);
    jpeg.embedICCProfile(true);
    jpeg.setResolution(300.0, 150.0, 2);

    RawTile rt = make_tile(stream);
    jpeg.injectMetadata(rt);

    const unsigned char* out = static_cast<const unsigned char*>(rt.data);
    const size_t olen = rt.dataLength;

    // Expected added lengths.
    size_t added = (10 + exif.size()) + (33 + xmp.size());
    const size_t num_icc = 1 + (icc.size() - 1) / MAX_DATA_BYTES;
    added += icc.size() + num_icc * 18;
    REQUIRE(olen == stream.size() + added);

    // Prefix identical except JFIF density bytes 13..17 (resolution update,
    // checked below).
    CHECK_MESSAGE(identical(out, stream.data(), 13),
                  "prefix[0..13) unchanged");
    REQUIRE(olen >= pos);
    CHECK_MESSAGE(identical(out + 18, stream.data() + 18, pos - 18),
                  "prefix[18..pos) unchanged");

    // Resolution update: JFIF at offset 2, density at 13..17 -> 300,150, units 2.
    CHECK_MESSAGE(out[13] == 2, "JFIF units updated to 2");
    CHECK_MESSAGE(read16(out + 14) == 300, "JFIF x resolution updated to 300");
    CHECK_MESSAGE(read16(out + 16) == 150, "JFIF y resolution updated to 150");

    // Walk markers from pos.
    size_t o = pos;

    // EXIF APP1
    REQUIRE(o + 4 <= olen);
    CHECK_MESSAGE(is_marker(out + o, 0xE1), "EXIF APP1 marker");
    CHECK_MESSAGE(read16(out + o + 2) == 8 + exif.size(),
                  "EXIF length field");
    REQUIRE(o + 10 + exif.size() <= olen);
    CHECK_MESSAGE(std::memcmp(out + o + 4, "Exif\0\0", 6) == 0,
                  "EXIF prefix");
    CHECK_MESSAGE(std::memcmp(out + o + 10, exif.data(), exif.size()) == 0,
                  "EXIF payload");
    o += 2 + read16(out + o + 2);

    // XMP APP1
    REQUIRE(o + 4 <= olen);
    CHECK_MESSAGE(is_marker(out + o, 0xE1), "XMP APP1 marker");
    CHECK_MESSAGE(read16(out + o + 2) == 31 + xmp.size(),
                  "XMP length field");
    REQUIRE(o + 33 + xmp.size() <= olen);
    CHECK_MESSAGE(std::memcmp(out + o + 4, "http://ns.adobe.com/xap/1.0/", 28) == 0,
                  "XMP prefix");
    CHECK_MESSAGE(out[o + 4 + 28] == 0x00, "XMP null terminator");
    CHECK_MESSAGE(std::memcmp(out + o + 4 + 29, xmp.data(), xmp.size()) == 0,
                  "XMP payload");
    o += 2 + read16(out + o + 2);

    // ICC APP2 markers
    REQUIRE(o + 4 <= olen);
    CHECK_MESSAGE(is_marker(out + o, 0xE2), "ICC APP2 marker");
    size_t n_seen = 0;
    std::vector<unsigned char> assembled;
    while (o + 1 < olen && out[o] == 0xFF && out[o + 1] == 0xE2) {
        REQUIRE(o + 18 <= olen);
        CHECK_MESSAGE(std::memcmp(out + o + 4, "ICC_PROFILE\0", 12) == 0,
                      "ICC_PROFILE id");
        CHECK_MESSAGE(out[o + 17] == num_icc, "ICC total count");
        CHECK_MESSAGE(out[o + 16] == n_seen + 1, "ICC sequence number");

        const unsigned int seg_len = read16(out + o + 2);
        REQUIRE(seg_len >= 2 + 14);
        const size_t plen = seg_len - 2 - 14;
        REQUIRE(o + 4 + 14 + plen <= olen);
        assembled.insert(assembled.end(), out + o + 18, out + o + 18 + plen);
        o += 2 + seg_len;
        ++n_seen;
    }
    CHECK_MESSAGE(n_seen == num_icc, "ICC marker count");
    CHECK_MESSAGE(assembled.size() == icc.size(), "ICC reassembled size");
    CHECK_MESSAGE(identical(assembled.data(),
                            reinterpret_cast<const unsigned char*>(icc.data()),
                            icc.size()),
                  "ICC reassembled identical");

    // Tail unchanged.
    REQUIRE(olen >= o);
    REQUIRE(olen - o == stream.size() - pos);
    CHECK_MESSAGE(identical(out + o, stream.data() + pos, stream.size() - pos),
                  "tail identical");
}


TEST_CASE("injectMetadata updates resolution without reallocating") {
    const std::vector<unsigned char> stream = make_stream();

    JPEGCompressor jpeg(75);
    jpeg.setResolution(96.0, 96.0, 1);
    RawTile rt = make_tile(stream);
    void* before = rt.data;

    jpeg.injectMetadata(rt);

    const unsigned char* out = static_cast<const unsigned char*>(rt.data);
    CHECK_MESSAGE(rt.data == before,
                  "buffer reused (no realloc) on fast path");
    CHECK_MESSAGE(rt.dataLength == stream.size(), "dataLength unchanged");
    REQUIRE(stream.size() >= 18);
    CHECK_MESSAGE(out[13] == 1, "JFIF units updated to 1");
    CHECK_MESSAGE(read16(out + 14) == 96, "JFIF x resolution updated to 96");
    CHECK_MESSAGE(read16(out + 16) == 96, "JFIF y resolution updated to 96");
    CHECK_MESSAGE(identical(out + 18, stream.data() + 18, stream.size() - 18),
                  "rest of stream unchanged");
}


TEST_CASE("injectMetadata leaves the stream untouched without metadata") {
    const std::vector<unsigned char> stream = make_stream();

    JPEGCompressor jpeg(75);
    RawTile rt = make_tile(stream);
    void* before = rt.data;

    jpeg.injectMetadata(rt);

    CHECK_MESSAGE(rt.data == before, "fully untouched");
    CHECK_MESSAGE(rt.dataLength == stream.size(), "dataLength unchanged");
    CHECK_MESSAGE(identical(static_cast<const unsigned char*>(rt.data),
                            stream.data(), stream.size()),
                  "bytes identical");
}


TEST_CASE("injectMetadata ignores an invalid SOI") {
    const std::vector<unsigned char> stream = make_stream();

    std::map<const std::string, const std::string> md;
    md.emplace("exif", std::string("x"));
    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedExifMetadata(true);

    RawTile rt = make_tile(stream);
    REQUIRE(rt.data != nullptr);
    static_cast<unsigned char*>(rt.data)[0] = 0x12;  // corrupt SOI
    void* before = rt.data;

    jpeg.injectMetadata(rt);

    CHECK_MESSAGE(rt.data == before, "corrupt SOI untouched");
    CHECK_MESSAGE(rt.dataLength == stream.size(), "dataLength unchanged");
}


TEST_CASE("injectMetadata ignores a truncated leading marker") {
    const std::vector<unsigned char> stream = make_stream();

    std::map<const std::string, const std::string> md;
    md.emplace("exif", std::string("x"));
    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedExifMetadata(true);

    std::vector<unsigned char> trunc = stream;
    trunc.resize(10);  // truncates inside the JFIF APP0 marker
    RawTile rt = make_tile(trunc);
    void* before = rt.data;

    jpeg.injectMetadata(rt);

    CHECK_MESSAGE(rt.data == before, "truncated leading marker untouched");
    CHECK_MESSAGE(rt.dataLength == trunc.size(), "dataLength unchanged");
}


TEST_CASE("injectMetadata enforces EXIF size limits") {
    const std::vector<unsigned char> stream = make_stream();

    const std::string big(65527, 'A');
    std::map<const std::string, const std::string> md;
    md.emplace("exif", big);
    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedExifMetadata(true);

    RawTile rt = make_tile(stream);
    jpeg.injectMetadata(rt);
    CHECK_MESSAGE(rt.dataLength == stream.size() + 10 + big.size(),
                  "max EXIF embedded");

    const std::string too_big = big + 'B';
    std::map<const std::string, const std::string> md2;
    md2.emplace("exif", too_big);
    JPEGCompressor jpeg2(75);
    jpeg2.setMetadata(md2);
    jpeg2.embedExifMetadata(true);

    RawTile rt2 = make_tile(stream);
    jpeg2.injectMetadata(rt2);
    CHECK_MESSAGE(rt2.dataLength == stream.size(), "oversized EXIF skipped");
}


TEST_CASE("injectMetadata enforces XMP size limits") {
    const std::vector<unsigned char> stream = make_stream();

    const std::string big(65504, 'A');
    std::map<const std::string, const std::string> md;
    md.emplace("xmp", big);
    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedXMPMetadata(true);

    RawTile rt = make_tile(stream);
    jpeg.injectMetadata(rt);
    CHECK_MESSAGE(rt.dataLength == stream.size() + 33 + big.size(),
                  "max XMP embedded");

    const std::string too_big = big + 'B';
    std::map<const std::string, const std::string> md2;
    md2.emplace("xmp", too_big);
    JPEGCompressor jpeg2(75);
    jpeg2.setMetadata(md2);
    jpeg2.embedXMPMetadata(true);

    RawTile rt2 = make_tile(stream);
    jpeg2.injectMetadata(rt2);
    CHECK_MESSAGE(rt2.dataLength == stream.size(), "oversized XMP skipped");
}


TEST_CASE("injectMetadata skips oversized ICC but still embeds EXIF") {
    const std::vector<unsigned char> stream = make_stream();
    const size_t pos = insertion_pos(stream.data(), stream.size());

    std::string huge_icc;
    const size_t huge_size = static_cast<size_t>(255) * MAX_DATA_BYTES + 1;
    for (size_t i = 0; i < huge_size; ++i)
        huge_icc += static_cast<char>(i & 0xFF);
    const std::string exif = "small";

    std::map<const std::string, const std::string> md;
    md.emplace("icc", huge_icc);
    md.emplace("exif", exif);
    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedICCProfile(true);
    jpeg.embedExifMetadata(true);

    RawTile rt = make_tile(stream);
    jpeg.injectMetadata(rt);

    CHECK_MESSAGE(rt.dataLength == stream.size() + 10 + exif.size(),
                  "huge ICC skipped, EXIF embedded");
    const unsigned char* out = static_cast<const unsigned char*>(rt.data);
    REQUIRE(rt.dataLength >= pos + 10 + exif.size());
    CHECK_MESSAGE(is_marker(out + pos, 0xE1),
                  "EXIF marker at insertion point (no ICC)");
    CHECK_MESSAGE(std::memcmp(out + pos + 4, "Exif\0\0", 6) == 0,
                  "EXIF prefix at insertion point");
}


TEST_CASE("injectMetadata sets capacity to the new length") {
    const std::vector<unsigned char> stream = make_stream();

    const std::string exif = "data";
    std::map<const std::string, const std::string> md;
    md.emplace("exif", exif);
    JPEGCompressor jpeg(75);
    jpeg.setMetadata(md);
    jpeg.embedExifMetadata(true);

    RawTile rt = make_tile(stream);
    jpeg.injectMetadata(rt);

    CHECK_MESSAGE(rt.capacity == rt.dataLength,
                  "capacity matches new length");
    CHECK_MESSAGE(rt.dataLength == stream.size() + 10 + exif.size(),
                  "dataLength includes EXIF segment");
}
