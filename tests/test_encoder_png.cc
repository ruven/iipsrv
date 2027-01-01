// Unit tests for PNGCompressor.
//
// Build and run with the Makefile in this directory:
//   make test_encoder_png
//   ./test_encoder_png
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "PNGCompressor.h"
#include "test_encoder_utils.h"

#include <png.h>

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct PngReadMemory {
  const unsigned char* data;
  std::size_t size;
  std::size_t position;
};

void png_read_memory(png_structp png, png_bytep output, png_size_t count) {
  PngReadMemory* memory =
      static_cast<PngReadMemory*>(png_get_io_ptr(png));
  if (memory->position + count > memory->size)
    png_error(png, "truncated PNG");
  std::memcpy(output, memory->data + memory->position, count);
  memory->position += count;
}

struct PngImage {
  unsigned int width;
  unsigned int height;
  int channels;
  int bit_depth;
  std::vector<unsigned char> pixels;

  PngImage() : width(0), height(0), channels(0), bit_depth(0) {}
};

bool decode_png(const unsigned char* data, std::size_t size, PngImage& image) {
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL,
                                           NULL);
  if (!png) return false;

  png_infop info = png_create_info_struct(png);
  if (!info) {
    png_destroy_read_struct(&png, NULL, NULL);
    return false;
  }

  png_bytep* rows = NULL;
  if (setjmp(png_jmpbuf(png))) {
    std::free(rows);
    png_destroy_read_struct(&png, &info, NULL);
    return false;
  }

  PngReadMemory memory;
  memory.data = data;
  memory.size = size;
  memory.position = 0;
  png_set_read_fn(png, &memory, png_read_memory);

  png_read_info(png, info);

  png_uint_32 width = 0;
  png_uint_32 height = 0;
  int bit_depth = 0;
  int color_type = 0;
  png_get_IHDR(png, info, &width, &height, &bit_depth, &color_type, NULL, NULL,
               NULL);

  if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
  if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
    png_set_expand_gray_1_2_4_to_8(png);
  if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
  if (bit_depth == 16 && test_encoder::little_endian()) png_set_swap(png);

  png_read_update_info(png, info);

  image.width = width;
  image.height = height;
  image.bit_depth = png_get_bit_depth(png, info);
  image.channels = png_get_channels(png, info);

  const std::size_t row_bytes = png_get_rowbytes(png, info);
  image.pixels.resize(row_bytes * height);

  rows = static_cast<png_bytep*>(
      std::malloc(sizeof(png_bytep) * static_cast<std::size_t>(height)));
  if (!rows) png_error(png, "out of memory");

  for (unsigned int y = 0; y < height; ++y)
    rows[y] = &image.pixels[static_cast<std::size_t>(y) * row_bytes];

  png_read_image(png, rows);
  png_read_end(png, NULL);

  std::free(rows);
  png_destroy_read_struct(&png, &info, NULL);
  return true;
}

struct PngMetadata {
  std::string icc;
  std::string xmp;
  std::string exif;
};

bool read_png_metadata(const unsigned char* data, std::size_t size,
                       PngMetadata& metadata) {
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL,
                                           NULL);
  if (!png) return false;

  png_infop info = png_create_info_struct(png);
  if (!info) {
    png_destroy_read_struct(&png, NULL, NULL);
    return false;
  }

  if (setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, NULL);
    return false;
  }

  PngReadMemory memory;
  memory.data = data;
  memory.size = size;
  memory.position = 0;
  png_set_read_fn(png, &memory, png_read_memory);

  png_read_info(png, info);

  png_charp name = NULL;
  int compression = 0;
  png_bytep profile = NULL;
  png_uint_32 profile_size = 0;
  if (png_get_iCCP(png, info, &name, &compression, &profile, &profile_size) &&
      profile != NULL) {
    metadata.icc.assign(reinterpret_cast<const char*>(profile), profile_size);
  }

  png_textp text = NULL;
  int text_count = 0;
  if (png_get_text(png, info, &text, &text_count) > 0) {
    for (int i = 0; i < text_count; ++i) {
      if (text[i].key != NULL &&
          std::strcmp(text[i].key, "XML:com.adobe.xmp") == 0) {
        metadata.xmp.assign(text[i].text, text[i].text_length);
      }
    }
  }

#ifdef PNG_eXIf_SUPPORTED
  png_uint_32 exif_size = 0;
  png_bytep exif = NULL;
  if (png_get_eXIf_1(png, info, &exif_size, &exif) != 0 && exif != NULL) {
    metadata.exif.assign(reinterpret_cast<const char*>(exif), exif_size);
  }
#endif

  png_destroy_read_struct(&png, &info, NULL);
  return true;
}

}  // namespace


TEST_CASE("PNG one-shot RGB is lossless") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 1);
  RawTile source = tile;

  PNGCompressor encoder(6);
  const unsigned int length = test_encoder::one_shot(encoder, tile);

  REQUIRE(length > 0);
  CHECK(tile.compressionType == ImageEncoding::PNG);
  CHECK(tile.dataLength == length);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(length >= 8);
  CHECK(data[0] == 0x89);
  CHECK(data[1] == 'P');
  CHECK(data[2] == 'N');
  CHECK(data[3] == 'G');

  PngImage image;
  REQUIRE(decode_png(data, length, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
  CHECK(image.bit_depth == 8);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}


TEST_CASE("PNG CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 2);
  RawTile one = tile;

  PNGCompressor one_encoder(6);
  test_encoder::one_shot(one_encoder, one);

  PNGCompressor cvt_encoder(6);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  PngImage image;
  REQUIRE(decode_png(buffer.data(), cvt_size, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
  CHECK(image.bit_depth == 8);
}


TEST_CASE("PNG RGBA is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 8, 3);
  test_encoder::fill_alpha_gradient(tile, 3);
  RawTile source = tile;

  PNGCompressor encoder(6);
  test_encoder::one_shot(encoder, tile);

  PngImage image;
  REQUIRE(decode_png(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 4);
  CHECK(image.bit_depth == 8);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}


TEST_CASE("PNG grayscale is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 1, 8, 4);
  RawTile source = tile;

  PNGCompressor encoder(6);
  test_encoder::one_shot(encoder, tile);

  PngImage image;
  REQUIRE(decode_png(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 1);
  CHECK(image.bit_depth == 8);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}


TEST_CASE("PNG gray+alpha is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 2, 8, 5);
  test_encoder::fill_alpha_gradient(tile, 5);
  RawTile source = tile;

  PNGCompressor encoder(6);
  test_encoder::one_shot(encoder, tile);

  PngImage image;
  REQUIRE(decode_png(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 2);
  CHECK(image.bit_depth == 8);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}


TEST_CASE("PNG 16-bit RGB is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 6);
  RawTile source = tile;

  PNGCompressor encoder(6);
  test_encoder::one_shot(encoder, tile);

  PngImage image;
  REQUIRE(decode_png(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 3);
  CHECK(image.bit_depth == 16);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_16(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2) == 0);
}


TEST_CASE("PNG 16-bit RGBA is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 16, 7);
  test_encoder::fill_alpha_gradient(tile, 7);
  RawTile source = tile;

  PNGCompressor encoder(6);
  test_encoder::one_shot(encoder, tile);

  PngImage image;
  REQUIRE(decode_png(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 4);
  CHECK(image.bit_depth == 16);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_16(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2) == 0);
}


TEST_CASE("PNG 16-bit CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 8);
  RawTile one = tile;

  PNGCompressor one_encoder(6);
  test_encoder::one_shot(one_encoder, one);

  PNGCompressor cvt_encoder(6);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  PngImage image;
  REQUIRE(decode_png(buffer.data(), cvt_size, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 3);
  CHECK(image.bit_depth == 16);
}


TEST_CASE("PNG CVT-style narrow image") {
  RawTile tile = test_encoder::make_uniform_tile(1, 1023, 3, 8, 128);
  RawTile one = tile;

  PNGCompressor one_encoder(6);
  test_encoder::one_shot(one_encoder, one);

  PNGCompressor cvt_encoder(6);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);
}


TEST_CASE("PNG rejects unsupported channel counts") {
  RawTile tile = test_encoder::make_tile(16, 16, 5, 8);
  PNGCompressor encoder(6);
  CHECK_THROWS_AS(encoder.Compress(tile), std::string);
}


TEST_CASE("PNG falls back to the highest supported depth") {
  PNGCompressor encoder(6);

  unsigned int bpc = 32;
  SampleType type = SampleType::FLOATINGPOINT;
  encoder.closestSupportedBitDepth(&bpc, &type);
  CHECK(bpc == 16);
  CHECK(type == SampleType::FIXEDPOINT);

  bpc = 16;
  type = SampleType::FIXEDPOINT;
  encoder.closestSupportedBitDepth(&bpc, &type);
  CHECK(bpc == 16);
  CHECK(type == SampleType::FIXEDPOINT);
}


TEST_CASE("PNG rejects unsupported bit depths and sample types") {
  SUBCASE("32-bit fixed point") {
    RawTile tile = test_encoder::make_tile(16, 16, 3, 32);
    PNGCompressor encoder(6);
    CHECK_THROWS_AS(encoder.Compress(tile), std::string);
  }

  SUBCASE("32-bit floating point") {
    RawTile tile(0, 0, 0, 0, 16, 16, 3, 32);
    tile.sampleType = SampleType::FLOATINGPOINT;
    tile.allocate();
    PNGCompressor encoder(6);
    CHECK_THROWS_AS(encoder.Compress(tile), std::string);
  }

  SUBCASE("CVT path") {
    RawTile tile = test_encoder::make_tile(16, 16, 3, 32);
    PNGCompressor encoder(6);
    CHECK_THROWS_AS(encoder.InitCompression(tile, 8), std::string);
  }
}


TEST_CASE("PNG embeds the ICC profile") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 10);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("icc", test_encoder::icc_profile());

  PNGCompressor encoder(6);
  encoder.setMetadata(metadata);
  encoder.embedICCProfile(true);
  test_encoder::one_shot(encoder, tile);

  PngMetadata embedded;
  REQUIRE(read_png_metadata(static_cast<const unsigned char*>(tile.data),
                            tile.dataLength, embedded));
  CHECK(embedded.icc == test_encoder::icc_profile());
}


TEST_CASE("PNG embeds the XMP packet") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 11);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("xmp", test_encoder::xmp_packet());

  PNGCompressor encoder(6);
  encoder.setMetadata(metadata);
  encoder.embedXMPMetadata(true);
  test_encoder::one_shot(encoder, tile);

  PngMetadata embedded;
  REQUIRE(read_png_metadata(static_cast<const unsigned char*>(tile.data),
                            tile.dataLength, embedded));
  CHECK(embedded.xmp == test_encoder::xmp_packet());
}


TEST_CASE("PNG embeds the EXIF payload") {
#ifdef PNG_eXIf_SUPPORTED
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 12);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("exif", test_encoder::exif_blob());

  PNGCompressor encoder(6);
  encoder.setMetadata(metadata);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  PngMetadata embedded;
  REQUIRE(read_png_metadata(static_cast<const unsigned char*>(tile.data),
                            tile.dataLength, embedded));
  CHECK(embedded.exif == test_encoder::exif_blob());
#else
  MESSAGE("libpng built without eXIf support");
#endif
}
