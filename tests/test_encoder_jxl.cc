// Unit tests for JXLCompressor.
//
// Build and run with the Makefile in this directory:
//   make test_encoder_jxl
//   ./test_encoder_jxl
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "JXLCompressor.h"
#include "test_encoder_utils.h"

#include <jxl/decode.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct JxlImage {
  unsigned int width;
  unsigned int height;
  unsigned int bit_depth;
  unsigned int exponent_bits;
  int channels;
  std::vector<unsigned char> pixels;

  JxlImage()
      : width(0), height(0), bit_depth(0), exponent_bits(0), channels(0) {}
};

bool decode_jxl(const unsigned char* data, std::size_t size, JxlImage& image) {
  JxlDecoder* decoder = JxlDecoderCreate(NULL);
  if (!decoder) return false;

  if (JxlDecoderSubscribeEvents(decoder, JXL_DEC_BASIC_INFO |
                                             JXL_DEC_FULL_IMAGE) !=
      JXL_DEC_SUCCESS) {
    JxlDecoderDestroy(decoder);
    return false;
  }

  if (JxlDecoderSetInput(decoder, data, size) != JXL_DEC_SUCCESS) {
    JxlDecoderDestroy(decoder);
    return false;
  }
  JxlDecoderCloseInput(decoder);

  JxlPixelFormat format = {0, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
  bool have_info = false;
  bool complete = false;

  for (;;) {
    const JxlDecoderStatus status = JxlDecoderProcessInput(decoder);

    if (status == JXL_DEC_ERROR || status == JXL_DEC_NEED_MORE_INPUT) break;

    if (status == JXL_DEC_BASIC_INFO) {
      JxlBasicInfo info;
      if (JxlDecoderGetBasicInfo(decoder, &info) != JXL_DEC_SUCCESS) break;

      image.width = info.xsize;
      image.height = info.ysize;
      image.bit_depth = info.bits_per_sample;
      image.exponent_bits = info.exponent_bits_per_sample;
      image.channels =
          static_cast<int>(info.num_color_channels) + (info.alpha_bits > 0 ? 1 : 0);

      format.num_channels = static_cast<uint32_t>(image.channels);
      // A 16 bit float codestream must be decoded as floats, not as uint16.
      if (info.exponent_bits_per_sample > 0)
        format.data_type = JXL_TYPE_FLOAT;
      else
        format.data_type =
            info.bits_per_sample == 16 ? JXL_TYPE_UINT16 : JXL_TYPE_UINT8;
      have_info = true;
    } else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
      if (!have_info) break;

      std::size_t buffer_size = 0;
      if (JxlDecoderImageOutBufferSize(decoder, &format, &buffer_size) !=
          JXL_DEC_SUCCESS)
        break;

      image.pixels.resize(buffer_size);
      if (JxlDecoderSetImageOutBuffer(decoder, &format, image.pixels.data(),
                                      image.pixels.size()) != JXL_DEC_SUCCESS)
        break;
    } else if (status == JXL_DEC_FULL_IMAGE) {
      complete = true;
    } else if (status == JXL_DEC_SUCCESS) {
      break;
    }
  }

  JxlDecoderDestroy(decoder);
  return complete;
}

struct JxlMetadata {
  std::string icc;
  std::string xmp;
  std::string exif;
};

bool read_jxl_metadata(const unsigned char* data, std::size_t size,
                       JxlMetadata& metadata) {
  JxlDecoder* decoder = JxlDecoderCreate(NULL);
  if (!decoder) return false;

  const int events = JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING |
                     JXL_DEC_BOX | JXL_DEC_BOX_COMPLETE;
  if (JxlDecoderSubscribeEvents(decoder, events) != JXL_DEC_SUCCESS) {
    JxlDecoderDestroy(decoder);
    return false;
  }

  if (JxlDecoderSetInput(decoder, data, size) != JXL_DEC_SUCCESS) {
    JxlDecoderDestroy(decoder);
    return false;
  }
  JxlDecoderCloseInput(decoder);

  std::string current_type;
  std::vector<unsigned char> current_box;

  for (;;) {
    const JxlDecoderStatus status = JxlDecoderProcessInput(decoder);

    if (status == JXL_DEC_ERROR || status == JXL_DEC_NEED_MORE_INPUT) break;

    if (status == JXL_DEC_COLOR_ENCODING) {
      std::size_t icc_size = 0;
      if (JxlDecoderGetICCProfileSize(
              decoder, JXL_COLOR_PROFILE_TARGET_ORIGINAL, &icc_size) ==
          JXL_DEC_SUCCESS) {
        std::vector<unsigned char> icc(icc_size);
        if (JxlDecoderGetColorAsICCProfile(
                decoder, JXL_COLOR_PROFILE_TARGET_ORIGINAL, icc.data(),
                icc.size()) == JXL_DEC_SUCCESS) {
          metadata.icc.assign(reinterpret_cast<const char*>(icc.data()),
                              icc.size());
        }
      }
    } else if (status == JXL_DEC_BOX) {
      JxlBoxType type;
      if (JxlDecoderGetBoxType(decoder, type, JXL_FALSE) == JXL_DEC_SUCCESS) {
        current_type.assign(type, 4);
        uint64_t box_size = 0;
        if ((current_type == "Exif" || current_type == "xml ") &&
            JxlDecoderGetBoxSizeContents(decoder, &box_size) ==
                JXL_DEC_SUCCESS) {
          current_box.resize(static_cast<std::size_t>(box_size));
          if (JxlDecoderSetBoxBuffer(decoder, current_box.data(),
                                     current_box.size()) != JXL_DEC_SUCCESS) {
            current_box.clear();
          }
        } else {
          current_box.clear();
        }
      }
    } else if (status == JXL_DEC_BOX_COMPLETE) {
      if (current_type == "Exif") {
        metadata.exif.assign(
            reinterpret_cast<const char*>(current_box.data()),
            current_box.size());
      } else if (current_type == "xml ") {
        metadata.xmp.assign(
            reinterpret_cast<const char*>(current_box.data()),
            current_box.size());
      }
      JxlDecoderReleaseBoxBuffer(decoder);
      current_box.clear();
    } else if (status == JXL_DEC_SUCCESS) {
      break;
    }
  }

  JxlDecoderDestroy(decoder);
  return true;
}

}  // namespace


TEST_CASE("JXL falls back without upgrading bit depth") {
  JXLCompressor encoder(-1);

  unsigned int bpc = 32;
  SampleType type = SampleType::FIXEDPOINT;
  encoder.closestSupportedBitDepth(&bpc, &type);
  CHECK(bpc == 32);
  CHECK(type == SampleType::FLOATINGPOINT);

  bpc = 16;
  type = SampleType::FIXEDPOINT;
  encoder.closestSupportedBitDepth(&bpc, &type);
  CHECK(bpc == 16);
  CHECK(type == SampleType::FIXEDPOINT);
}


TEST_CASE("JXL 16 bit float output converts from a float32 buffer") {
  const unsigned int width = 16;
  const unsigned int height = 16;
  const unsigned int channels = 3;
  const std::size_t count = width * height * channels;

  RawTile tile(0, 0, 0, 0, width, height, channels, 32);
  tile.sampleType = SampleType::FLOATINGPOINT;
  tile.allocate();

  std::vector<float> source(count);
  float* pixels = static_cast<float*>(tile.data);
  for (std::size_t i = 0; i < count; ++i) {
    source[i] = static_cast<float>(i % 128) / 128.0f;
    pixels[i] = source[i];
  }
  tile.dataLength = static_cast<uint32_t>(count * sizeof(float));

  JXLCompressor encoder(-1);
  encoder.setBitDepth(16);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.bit_depth == 16);
  CHECK(image.exponent_bits == 5);
  CHECK(image.channels == static_cast<int>(channels));
  REQUIRE(image.pixels.size() == count * sizeof(float));

  // Half precision introduces a small rounding error, but no large change.
  const float* decoded = reinterpret_cast<const float*>(image.pixels.data());
  for (std::size_t i = 0; i < count; ++i) {
    CHECK(std::fabs(decoded[i] - source[i]) < 0.0005f);
  }
}


TEST_CASE("JXL 16 bit float output preserves alpha") {
  const unsigned int width = 8;
  const unsigned int height = 8;
  const unsigned int channels = 4;
  const std::size_t count = width * height * channels;

  RawTile tile(0, 0, 0, 0, width, height, channels, 32);
  tile.sampleType = SampleType::FLOATINGPOINT;
  tile.allocate();

  float* pixels = static_cast<float*>(tile.data);
  for (std::size_t i = 0; i < count; ++i) pixels[i] = 0.5f;
  for (unsigned int p = 0; p < width * height; ++p)
    pixels[p * channels + 3] = static_cast<float>(p) / (width * height);
  tile.dataLength = static_cast<uint32_t>(count * sizeof(float));

  JXLCompressor encoder(-1);
  encoder.setBitDepth(16);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.bit_depth == 16);
  CHECK(image.exponent_bits == 5);
  CHECK(image.channels == static_cast<int>(channels));
}


TEST_CASE("JXL lossless RGB is readable") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 1);
  RawTile source = tile;

  JXLCompressor encoder(-1);
  const unsigned int length = test_encoder::one_shot(encoder, tile);

  REQUIRE(length > 0);
  CHECK(tile.compressionType == ImageEncoding::JXL);
  CHECK(tile.dataLength == length);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(length >= 2);
  CHECK(data[0] == 0xFF);
  CHECK(data[1] == 0x0A);

  JxlImage image;
  REQUIRE(decode_jxl(data, length, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 8);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) == 0);
}


TEST_CASE("JXL lossy output is readable") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 2);
  RawTile source = tile;

  JXLCompressor encoder(60);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 8);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::mean_abs_diff_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) < 20.0);
}


TEST_CASE("JXL lossless RGBA preserves alpha") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 8, 3);
  test_encoder::fill_alpha_gradient(tile, 3);
  RawTile source = tile;

  JXLCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 8);
  CHECK(image.channels == 4);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) == 0);
}


TEST_CASE("JXL CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 4);
  RawTile one = tile;

  JXLCompressor one_encoder(-1);
  test_encoder::one_shot(one_encoder, one);

  JXLCompressor cvt_encoder(-1);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  JxlImage image;
  REQUIRE(decode_jxl(buffer.data(), cvt_size, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 8);
  CHECK(image.channels == 3);
}


TEST_CASE("JXL CVT-style narrow images") {
  for (unsigned int width = 1; width <= 4; ++width) {
    RawTile tile = test_encoder::make_uniform_tile(width, 1023, 3, 8, 128);
    RawTile one = tile;

    JXLCompressor one_encoder(-1);
    test_encoder::one_shot(one_encoder, one);

    JXLCompressor cvt_encoder(-1);
    std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
    const std::size_t cvt_size = test_encoder::cvt_encode(
        cvt_encoder, tile, buffer.data(), buffer.size());

    INFO("width = " << width);
    REQUIRE(cvt_size == one.dataLength);
    CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);
  }
}


TEST_CASE("JXL grayscale is preserved") {
  RawTile tile = test_encoder::make_tile(129, 130, 1, 8, 5);
  RawTile source = tile;

  JXLCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 8);
  CHECK(image.channels == 1);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) == 0);
}


TEST_CASE("JXL gray+alpha is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 2, 8, 6);
  test_encoder::fill_alpha_gradient(tile, 6);
  RawTile source = tile;

  JXLCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 8);
  CHECK(image.channels == 2);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) == 0);
}


TEST_CASE("JXL 16-bit RGB is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 7);
  RawTile source = tile;

  JXLCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  CHECK(tile.bpc == 16);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 16);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_16(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2) == 0);
}


TEST_CASE("JXL 16-bit RGBA is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 16, 8);
  test_encoder::fill_alpha_gradient(tile, 8);
  RawTile source = tile;

  JXLCompressor encoder(-1);
  test_encoder::one_shot(encoder, tile);

  JxlImage image;
  REQUIRE(decode_jxl(static_cast<const unsigned char*>(tile.data),
                     tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.bit_depth == 16);
  CHECK(image.channels == 4);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_16(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2) == 0);
}


TEST_CASE("JXL rejects unsupported channel counts") {
  RawTile tile = test_encoder::make_tile(16, 16, 5, 8);
  JXLCompressor encoder(-1);
  CHECK_THROWS_AS(encoder.Compress(tile), std::string);
}


TEST_CASE("JXL CompressStrip rejects a zero-height tile") {
  JXLCompressor encoder(75);
  unsigned char* output = NULL;
  CHECK_THROWS_WITH_AS(encoder.CompressStrip(NULL, &output, 1),
                       "JXLCompressor :: Invalid zero-height tile",
                       std::string);
  CHECK(output == NULL);
}


TEST_CASE("JXL embeds the ICC profile") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 10);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("icc", test_encoder::icc_profile());

  JXLCompressor encoder(-1);
  encoder.setMetadata(metadata);
  encoder.embedICCProfile(true);
  test_encoder::one_shot(encoder, tile);

  JxlMetadata embedded;
  REQUIRE(read_jxl_metadata(static_cast<const unsigned char*>(tile.data),
                            tile.dataLength, embedded));
  CHECK(embedded.icc == test_encoder::icc_profile());
}


TEST_CASE("JXL embeds the XMP packet") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 11);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("xmp", test_encoder::xmp_packet());

  JXLCompressor encoder(-1);
  encoder.setMetadata(metadata);
  encoder.embedXMPMetadata(true);
  test_encoder::one_shot(encoder, tile);

  JxlMetadata embedded;
  REQUIRE(read_jxl_metadata(static_cast<const unsigned char*>(tile.data),
                            tile.dataLength, embedded));
  CHECK(embedded.xmp == test_encoder::xmp_packet());
}


TEST_CASE("JXL embeds the EXIF payload") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 12);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("exif", test_encoder::exif_blob());

  JXLCompressor encoder(-1);
  encoder.setMetadata(metadata);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  JxlMetadata embedded;
  REQUIRE(read_jxl_metadata(static_cast<const unsigned char*>(tile.data),
                            tile.dataLength, embedded));

  // JPEG XL prefixes the EXIF box content with a 4-byte TIFF header offset.
  const std::string expected = std::string(4, '\0') + test_encoder::exif_blob();
  CHECK(embedded.exif == expected);
}
