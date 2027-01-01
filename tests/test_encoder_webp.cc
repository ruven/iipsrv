// Unit tests for WebPCompressor.
//
// Build and run with the Makefile in this directory:
//   make test_encoder_webp
//   ./test_encoder_webp
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "WebPCompressor.h"
#include "test_encoder_utils.h"

#include <webp/decode.h>
#include <webp/mux.h>

#include <cstddef>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct WebPImage {
  unsigned int width;
  unsigned int height;
  int channels;
  std::vector<unsigned char> pixels;

  WebPImage() : width(0), height(0), channels(0) {}
};

bool decode_webp(const unsigned char* data, std::size_t size, bool alpha,
                 WebPImage& image) {
  int width = 0;
  int height = 0;
  if (!WebPGetInfo(data, size, &width, &height)) return false;

  unsigned char* pixels =
      alpha ? WebPDecodeRGBA(data, size, &width, &height)
            : WebPDecodeRGB(data, size, &width, &height);
  if (!pixels) return false;

  image.width = static_cast<unsigned int>(width);
  image.height = static_cast<unsigned int>(height);
  image.channels = alpha ? 4 : 3;
  const std::size_t length = static_cast<std::size_t>(width) * height *
                             static_cast<std::size_t>(image.channels);
  image.pixels.assign(pixels, pixels + length);
  WebPFree(pixels);
  return true;
}

struct WebPMetadata {
  std::string icc;
  std::string xmp;
  std::string exif;
};

bool read_webp_metadata(const unsigned char* data, std::size_t size,
                        WebPMetadata& metadata) {
  WebPData input;
  input.bytes = data;
  input.size = size;

  WebPMux* mux = WebPMuxCreate(&input, 1);
  if (!mux) return false;

  WebPData chunk;
  if (WebPMuxGetChunk(mux, "ICCP", &chunk) == WEBP_MUX_OK) {
    metadata.icc.assign(reinterpret_cast<const char*>(chunk.bytes),
                        chunk.size);
  }
  if (WebPMuxGetChunk(mux, "XMP ", &chunk) == WEBP_MUX_OK) {
    metadata.xmp.assign(reinterpret_cast<const char*>(chunk.bytes),
                        chunk.size);
  }
  if (WebPMuxGetChunk(mux, "EXIF", &chunk) == WEBP_MUX_OK) {
    metadata.exif.assign(reinterpret_cast<const char*>(chunk.bytes),
                         chunk.size);
  }

  WebPMuxDelete(mux);
  return true;
}

}  // namespace


TEST_CASE("WebP lossless RGB is lossless") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 1);
  RawTile source = tile;

  WebPCompressor encoder(-1);
  const unsigned int length = test_encoder::one_shot(encoder, tile);

  REQUIRE(length > 0);
  CHECK(tile.compressionType == ImageEncoding::WEBP);
  CHECK(tile.dataLength == length);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(length >= 12);
  CHECK(std::memcmp(data, "RIFF", 4) == 0);
  CHECK(std::memcmp(data + 8, "WEBP", 4) == 0);

  WebPImage image;
  REQUIRE(decode_webp(data, length, false, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}


TEST_CASE("WebP lossless RGBA is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 8, 2);
  test_encoder::fill_alpha_gradient(tile, 2);
  RawTile source = tile;

  WebPCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  WebPImage image;
  REQUIRE(decode_webp(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, true, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 4);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}


TEST_CASE("WebP lossy output is readable") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 3);
  RawTile source = tile;

  WebPCompressor encoder(80);
  test_encoder::one_shot(encoder, tile);

  WebPImage image;
  REQUIRE(decode_webp(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, false, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::mean_abs_diff_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) < 20.0);
}


TEST_CASE("WebP CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 4);
  RawTile one = tile;

  WebPCompressor one_encoder(-1);
  test_encoder::one_shot(one_encoder, one);

  WebPCompressor cvt_encoder(-1);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  WebPImage image;
  REQUIRE(decode_webp(buffer.data(), cvt_size, false, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
}


TEST_CASE("WebP CVT-style narrow image") {
  RawTile tile = test_encoder::make_uniform_tile(1, 1023, 3, 8, 128);
  RawTile one = tile;

  WebPCompressor one_encoder(-1);
  test_encoder::one_shot(one_encoder, one);

  WebPCompressor cvt_encoder(-1);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);
}


TEST_CASE("WebP CVT-style chunk boundary keeps the final byte") {
  // These dimensions produce a compressed stream whose strip chunks end one
  // byte short of the last byte, which the old Finish() silently dropped.
  const unsigned int cases[][2] = {{1, 1020}, {1, 1023}, {3, 1016}};

  for (const auto& dimensions : cases) {
    const unsigned int width = dimensions[0];
    const unsigned int height = dimensions[1];

    RawTile tile = test_encoder::make_edge_contrast_tile(
        width, height, 3, 8, 128, 200);
    RawTile one = tile;

    WebPCompressor one_encoder(-1);
    test_encoder::one_shot(one_encoder, one);

    WebPCompressor cvt_encoder(-1);
    std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
    const std::size_t cvt_size = test_encoder::cvt_encode(
        cvt_encoder, tile, buffer.data(), buffer.size());

    INFO("width = " << width << ", height = " << height);
    REQUIRE(cvt_size == one.dataLength);
    CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);
  }
}


TEST_CASE("WebP grayscale is duplicated to RGB") {
  RawTile tile = test_encoder::make_tile(129, 130, 1, 8, 5);
  RawTile source = tile;

  WebPCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  WebPImage image;
  REQUIRE(decode_webp(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, false, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 3);

  const std::vector<unsigned char> expected =
      test_encoder::triplicate_gray_8(source);
  REQUIRE(image.pixels.size() == expected.size());
  CHECK(std::memcmp(image.pixels.data(), expected.data(), expected.size()) == 0);
}


TEST_CASE("WebP embeds the ICC profile") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 10);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("icc", test_encoder::icc_profile());

  WebPCompressor encoder(-1);
  encoder.setMetadata(metadata);
  encoder.embedICCProfile(true);
  test_encoder::one_shot(encoder, tile);

  WebPMetadata embedded;
  REQUIRE(read_webp_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.icc == test_encoder::icc_profile());
}


TEST_CASE("WebP embeds the XMP packet") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 11);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("xmp", test_encoder::xmp_packet());

  WebPCompressor encoder(-1);
  encoder.setMetadata(metadata);
  encoder.embedXMPMetadata(true);
  test_encoder::one_shot(encoder, tile);

  WebPMetadata embedded;
  REQUIRE(read_webp_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.xmp == test_encoder::xmp_packet());
}


TEST_CASE("WebP embeds the EXIF payload") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 12);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("exif", test_encoder::exif_blob());

  WebPCompressor encoder(-1);
  encoder.setMetadata(metadata);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  WebPMetadata embedded;
  REQUIRE(read_webp_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.exif == test_encoder::exif_blob());
}


TEST_CASE("WebP rejects non-8-bit input") {
  RawTile tile = test_encoder::make_tile(16, 16, 3, 16, 20);
  WebPCompressor encoder(75);
  CHECK_THROWS_AS(test_encoder::one_shot(encoder, tile), std::string);
}


TEST_CASE("WebP InitCompression rejects non-8-bit input") {
  RawTile tile = test_encoder::make_tile(16, 16, 3, 16, 21);
  WebPCompressor encoder(75);
  CHECK_THROWS_AS(encoder.InitCompression(tile, 128), std::string);
}


TEST_CASE("WebP CompressStrip rejects a zero-height tile") {
  WebPCompressor encoder(75);
  unsigned char* output = NULL;
  CHECK_THROWS_WITH_AS(encoder.CompressStrip(NULL, &output, 1),
                       "WebPCompressor :: Invalid zero-height tile",
                       std::string);
  CHECK(output == NULL);
}
