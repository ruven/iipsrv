// Unit tests for AVIFCompressor.
//
// Build and run with the Makefile in this directory:
//   make test_encoder_avif
//   ./test_encoder_avif
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "AVIFCompressor.h"
#include "test_encoder_utils.h"

#include <avif/avif.h>

#include <cstddef>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct AvifImage {
  unsigned int width;
  unsigned int height;
  unsigned int depth;
  unsigned int output_depth;
  int channels;
  bool alpha_present;
  std::vector<unsigned char> pixels;

  AvifImage()
      : width(0),
        height(0),
        depth(0),
        output_depth(8),
        channels(0),
        alpha_present(false) {}
};

bool decode_avif(const unsigned char* data, std::size_t size, bool alpha,
                 AvifImage& image, unsigned int output_depth = 8) {
  avifDecoder* decoder = avifDecoderCreate();
  if (!decoder) return false;

  avifResult result = avifDecoderSetIOMemory(decoder, data, size);
  if (result != AVIF_RESULT_OK) {
    avifDecoderDestroy(decoder);
    return false;
  }

  result = avifDecoderParse(decoder);
  if (result != AVIF_RESULT_OK) {
    avifDecoderDestroy(decoder);
    return false;
  }

  result = avifDecoderNextImage(decoder);
  if (result != AVIF_RESULT_OK) {
    avifDecoderDestroy(decoder);
    return false;
  }

  const avifImage* decoded = decoder->image;
  image.width = decoded->width;
  image.height = decoded->height;
  image.depth = decoded->depth;
  image.output_depth = output_depth;
  image.alpha_present = decoder->alphaPresent;
  image.channels = alpha ? 4 : 3;

  avifRGBImage rgb;
  avifRGBImageSetDefaults(&rgb, decoded);
  rgb.format = alpha ? AVIF_RGB_FORMAT_RGBA : AVIF_RGB_FORMAT_RGB;
  rgb.depth = output_depth;

  result = avifRGBImageAllocatePixels(&rgb);
  if (result != AVIF_RESULT_OK) {
    avifDecoderDestroy(decoder);
    return false;
  }

  result = avifImageYUVToRGB(decoded, &rgb);
  if (result != AVIF_RESULT_OK) {
    avifRGBImageFreePixels(&rgb);
    avifDecoderDestroy(decoder);
    return false;
  }

  const std::size_t bytes_per_sample = output_depth > 8 ? 2 : 1;
  const std::size_t row_bytes =
      static_cast<std::size_t>(rgb.width) * image.channels * bytes_per_sample;
  image.pixels.resize(row_bytes * rgb.height);
  for (unsigned int y = 0; y < rgb.height; ++y) {
    std::memcpy(&image.pixels[static_cast<std::size_t>(y) * row_bytes],
                rgb.pixels + static_cast<std::size_t>(y) * rgb.rowBytes,
                row_bytes);
  }

  avifRGBImageFreePixels(&rgb);
  avifDecoderDestroy(decoder);
  return true;
}

struct AvifMetadata {
  std::string icc;
  std::string xmp;
  std::string exif;
};

bool read_avif_metadata(const unsigned char* data, std::size_t size,
                        AvifMetadata& metadata) {
  avifDecoder* decoder = avifDecoderCreate();
  if (!decoder) return false;

  if (avifDecoderSetIOMemory(decoder, data, size) != AVIF_RESULT_OK) {
    avifDecoderDestroy(decoder);
    return false;
  }

  if (avifDecoderParse(decoder) != AVIF_RESULT_OK) {
    avifDecoderDestroy(decoder);
    return false;
  }

  const avifImage* image = decoder->image;
  if (image->icc.size > 0 && image->icc.data != NULL) {
    metadata.icc.assign(reinterpret_cast<const char*>(image->icc.data),
                        image->icc.size);
  }
  if (image->xmp.size > 0 && image->xmp.data != NULL) {
    metadata.xmp.assign(reinterpret_cast<const char*>(image->xmp.data),
                        image->xmp.size);
  }
  if (image->exif.size > 0 && image->exif.data != NULL) {
    metadata.exif.assign(reinterpret_cast<const char*>(image->exif.data),
                         image->exif.size);
  }

  avifDecoderDestroy(decoder);
  return true;
}

std::size_t count_different_16_to_12(const unsigned short* source,
                                     const unsigned short* decoded,
                                     std::size_t n,
                                     unsigned int tolerance = 0) {
  std::size_t different = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned int expected = source[i] >> 4;
    const unsigned int actual = decoded[i];
    const unsigned int diff =
        expected > actual ? expected - actual : actual - expected;
    if (diff > tolerance) ++different;
  }
  return different;
}

double mean_abs_diff_16_to_12(const unsigned short* source,
                              const unsigned short* decoded, std::size_t n) {
  if (n == 0) return 0.0;
  double sum = 0.0;
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned int expected = source[i] >> 4;
    const unsigned int actual = decoded[i];
    sum += expected > actual ? expected - actual : actual - expected;
  }
  return sum / static_cast<double>(n);
}

}  // namespace


TEST_CASE("AVIF lossless RGB is readable") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 1);
  RawTile source = tile;

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  const unsigned int length = test_encoder::one_shot(encoder, tile);

  REQUIRE(length > 0);
  CHECK(tile.compressionType == ImageEncoding::AVIF);
  CHECK(tile.dataLength == length);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(length >= 12);
  CHECK(std::memcmp(data + 4, "ftyp", 4) == 0);

  AvifImage image;
  REQUIRE(decode_avif(data, length, false, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 8);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength, 1) == 0);
}


TEST_CASE("AVIF lossy output is readable") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 2);
  RawTile source = tile;

  AVIFCompressor encoder(60);
  encoder.setCodec(0);
  test_encoder::one_shot(encoder, tile);

  AvifImage image;
  REQUIRE(decode_avif(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, false, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 8);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::mean_abs_diff_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) < 20.0);
}


TEST_CASE("AVIF lossless RGBA preserves alpha") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 8, 3);
  test_encoder::fill_alpha_gradient(tile, 3);
  RawTile source = tile;

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  test_encoder::one_shot(encoder, tile);

  AvifImage image;
  REQUIRE(decode_avif(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, true, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 8);
  CHECK(image.channels == 4);
  CHECK(image.alpha_present);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength, 1) == 0);
}


TEST_CASE("AVIF CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 4);
  RawTile one = tile;

  AVIFCompressor one_encoder(-1);
  one_encoder.setCodec(0);
  test_encoder::one_shot(one_encoder, one);

  AVIFCompressor cvt_encoder(-1);
  cvt_encoder.setCodec(0);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  AvifImage image;
  REQUIRE(decode_avif(buffer.data(), cvt_size, false, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 8);
  CHECK(image.channels == 3);
}


TEST_CASE("AVIF CVT-style narrow images") {
  for (unsigned int width = 1; width <= 4; ++width) {
    RawTile tile = test_encoder::make_uniform_tile(width, 1023, 3, 8, 128);
    RawTile one = tile;

    AVIFCompressor one_encoder(-1);
    one_encoder.setCodec(0);
    test_encoder::one_shot(one_encoder, one);

    AVIFCompressor cvt_encoder(-1);
    cvt_encoder.setCodec(0);
    std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
    const std::size_t cvt_size = test_encoder::cvt_encode(
        cvt_encoder, tile, buffer.data(), buffer.size());

    INFO("width = " << width);
    REQUIRE(cvt_size == one.dataLength);
    CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);
  }
}


TEST_CASE("AVIF grayscale is duplicated to RGB") {
  RawTile tile = test_encoder::make_tile(129, 130, 1, 8, 5);
  RawTile source = tile;

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  test_encoder::one_shot(encoder, tile);

  AvifImage image;
  REQUIRE(decode_avif(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, false, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 8);
  CHECK(image.channels == 3);

  const std::vector<unsigned char> expected =
      test_encoder::triplicate_gray_8(source);
  REQUIRE(image.pixels.size() == expected.size());
  CHECK(test_encoder::count_different_8(image.pixels.data(), expected.data(),
                                        expected.size(), 0) == 0);
}


TEST_CASE("AVIF default codec choice is auto") {
  RawTile tile = test_encoder::make_tile(32, 32, 3, 8, 6);
  AVIFCompressor encoder(-1);
  CHECK_NOTHROW(test_encoder::one_shot(encoder, tile));
  CHECK(tile.dataLength > 0);
}


TEST_CASE("AVIF rejects unsupported bit depths and sample types") {
  SUBCASE("32-bit fixed point") {
    RawTile tile = test_encoder::make_tile(16, 16, 3, 32);
    AVIFCompressor encoder(-1);
    encoder.setCodec(0);
    CHECK_THROWS_AS(encoder.Compress(tile), std::string);
  }

  SUBCASE("32-bit floating point") {
    RawTile tile(0, 0, 0, 0, 16, 16, 3, 32);
    tile.sampleType = SampleType::FLOATINGPOINT;
    tile.allocate();
    AVIFCompressor encoder(-1);
    encoder.setCodec(0);
    CHECK_THROWS_AS(encoder.Compress(tile), std::string);
  }
}


TEST_CASE("AVIF CompressStrip rejects a zero-height tile") {
  AVIFCompressor encoder(75);
  unsigned char* output = NULL;
  CHECK_THROWS_WITH_AS(encoder.CompressStrip(NULL, &output, 1),
                       "AVIFCompressor :: Invalid zero-height tile",
                       std::string);
  CHECK(output == NULL);
}


TEST_CASE("AVIF embeds the ICC profile") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 10);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("icc", test_encoder::icc_profile());

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  encoder.setMetadata(metadata);
  encoder.embedICCProfile(true);
  test_encoder::one_shot(encoder, tile);

  AvifMetadata embedded;
  REQUIRE(read_avif_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.icc == test_encoder::icc_profile());
}


TEST_CASE("AVIF embeds the XMP packet") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 11);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("xmp", test_encoder::xmp_packet());

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  encoder.setMetadata(metadata);
  encoder.embedXMPMetadata(true);
  test_encoder::one_shot(encoder, tile);

  AvifMetadata embedded;
  REQUIRE(read_avif_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.xmp == test_encoder::xmp_packet());
}


TEST_CASE("AVIF embeds the EXIF payload") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 12);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("exif", test_encoder::exif_blob());

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  encoder.setMetadata(metadata);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  AvifMetadata embedded;
  REQUIRE(read_avif_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.exif == test_encoder::exif_blob());
}


TEST_CASE("AVIF omits the ICC profile when embedding is disabled") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 13);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("icc", test_encoder::icc_profile());

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  encoder.setMetadata(metadata);
  test_encoder::one_shot(encoder, tile);

  AvifMetadata embedded;
  REQUIRE(read_avif_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.icc.empty());
}


TEST_CASE("AVIF omits the XMP packet when embedding is disabled") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 14);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("xmp", test_encoder::xmp_packet());

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  encoder.setMetadata(metadata);
  test_encoder::one_shot(encoder, tile);

  AvifMetadata embedded;
  REQUIRE(read_avif_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.xmp.empty());
}


TEST_CASE("AVIF omits the EXIF payload when embedding is disabled") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 15);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("exif", test_encoder::exif_blob());

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  encoder.setMetadata(metadata);
  test_encoder::one_shot(encoder, tile);

  AvifMetadata embedded;
  REQUIRE(read_avif_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.exif.empty());
}


TEST_CASE("AVIF 16-bit RGB is encoded as 12-bit") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 20);
  RawTile source = tile;

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  test_encoder::one_shot(encoder, tile);

  CHECK(tile.bpc == 16);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(tile.capacity >= tile.dataLength);

  RawTile copy(tile);
  CHECK(copy.capacity >= copy.dataLength);
  CHECK(std::memcmp(copy.data, tile.data, tile.dataLength) == 0);

  AvifImage image;
  REQUIRE(decode_avif(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, false, image, 12));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 12);
  CHECK(image.output_depth == 12);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  // libavif rounds the 16 to 12 bit rescale, so allow a one step difference
  CHECK(count_different_16_to_12(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2, 1) == 0);
}


TEST_CASE("AVIF 16-bit RGBA preserves alpha") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 16, 21);
  test_encoder::fill_alpha_gradient(tile, 21);
  RawTile source = tile;

  AVIFCompressor encoder(-1);
  encoder.setCodec(0);
  test_encoder::one_shot(encoder, tile);

  AvifImage image;
  REQUIRE(decode_avif(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, true, image, 12));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 12);
  CHECK(image.output_depth == 12);
  CHECK(image.channels == 4);
  CHECK(image.alpha_present);
  REQUIRE(image.pixels.size() == source.dataLength);
  // libavif rounds the 16 to 12 bit rescale, so allow a one step difference
  CHECK(count_different_16_to_12(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2, 1) == 0);
}


TEST_CASE("AVIF 16-bit lossy output is readable") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 22);
  RawTile source = tile;

  AVIFCompressor encoder(60);
  encoder.setCodec(0);
  test_encoder::one_shot(encoder, tile);

  AvifImage image;
  REQUIRE(decode_avif(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, false, image, 12));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 12);
  CHECK(image.output_depth == 12);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(mean_abs_diff_16_to_12(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2) < 320.0);
}


TEST_CASE("AVIF 16-bit CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 23);
  RawTile one = tile;

  AVIFCompressor one_encoder(-1);
  one_encoder.setCodec(0);
  test_encoder::one_shot(one_encoder, one);

  AVIFCompressor cvt_encoder(-1);
  cvt_encoder.setCodec(0);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  AvifImage image;
  REQUIRE(decode_avif(buffer.data(), cvt_size, false, image, 12));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.depth == 12);
  CHECK(image.output_depth == 12);
  CHECK(image.channels == 3);
}
