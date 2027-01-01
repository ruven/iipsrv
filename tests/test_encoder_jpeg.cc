// Unit tests for JPEGCompressor.
//
// Build and run with the Makefile in this directory:
//   make test_encoder_jpeg
//   ./test_encoder_jpeg
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "JPEGCompressor.h"
#include "test_encoder_utils.h"

#include <jpeglib.h>

#include <csetjmp>
#include <cstddef>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct JpegErrorMgr {
  jpeg_error_mgr pub;
  jmp_buf jump;
};

void jpeg_error_exit(j_common_ptr cinfo) {
  JpegErrorMgr* error = reinterpret_cast<JpegErrorMgr*>(cinfo->err);
  longjmp(error->jump, 1);
}

struct JpegImage {
  unsigned int width;
  unsigned int height;
  int channels;
  std::vector<unsigned char> pixels;

  JpegImage() : width(0), height(0), channels(0) {}
};

bool decode_jpeg(const unsigned char* data, std::size_t size,
                 JpegImage& image) {
  jpeg_decompress_struct cinfo;
  JpegErrorMgr error;
  cinfo.err = jpeg_std_error(&error.pub);
  error.pub.error_exit = jpeg_error_exit;

  bool created = false;
  if (setjmp(error.jump)) {
    if (created) jpeg_destroy_decompress(&cinfo);
    return false;
  }

  jpeg_create_decompress(&cinfo);
  created = true;
  jpeg_mem_src(&cinfo, const_cast<unsigned char*>(data),
               static_cast<unsigned long>(size));
  jpeg_read_header(&cinfo, TRUE);
  jpeg_start_decompress(&cinfo);

  image.width = cinfo.output_width;
  image.height = cinfo.output_height;
  image.channels = cinfo.output_components;

  const std::size_t row_stride =
      static_cast<std::size_t>(image.width) * image.channels;
  image.pixels.resize(row_stride * image.height);

  while (cinfo.output_scanline < cinfo.output_height) {
    JSAMPROW row =
        &image.pixels[static_cast<std::size_t>(cinfo.output_scanline) *
                      row_stride];
    jpeg_read_scanlines(&cinfo, &row, 1);
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  return true;
}

struct JpegMetadata {
  std::string icc;
  std::string xmp;
  std::string exif;
};

bool read_jpeg_metadata(const unsigned char* data, std::size_t size,
                        JpegMetadata& metadata) {
  jpeg_decompress_struct cinfo;
  JpegErrorMgr error;
  cinfo.err = jpeg_std_error(&error.pub);
  error.pub.error_exit = jpeg_error_exit;

  bool created = false;
  if (setjmp(error.jump)) {
    if (created) jpeg_destroy_decompress(&cinfo);
    return false;
  }

  jpeg_create_decompress(&cinfo);
  created = true;
  jpeg_save_markers(&cinfo, JPEG_APP0 + 1, 0xFFFF);
  jpeg_save_markers(&cinfo, JPEG_APP0 + 2, 0xFFFF);
  jpeg_mem_src(&cinfo, const_cast<unsigned char*>(data),
               static_cast<unsigned long>(size));
  jpeg_read_header(&cinfo, TRUE);

  std::vector<std::string> icc_parts;

  for (jpeg_saved_marker_ptr marker = cinfo.marker_list; marker != NULL;
       marker = marker->next) {
    const unsigned char* marker_data = marker->data;
    const std::size_t marker_size = marker->data_length;

    if (marker->marker == JPEG_APP0 + 1) {
      static const char xmp_prefix[] = "http://ns.adobe.com/xap/1.0/";
      const std::size_t xmp_prefix_size = sizeof(xmp_prefix);
      if (marker_size >= xmp_prefix_size &&
          std::memcmp(marker_data, xmp_prefix, xmp_prefix_size) == 0) {
        metadata.xmp.assign(
            reinterpret_cast<const char*>(marker_data + xmp_prefix_size),
            marker_size - xmp_prefix_size);
      } else if (marker_size >= 6 &&
                 std::memcmp(marker_data, "Exif\0\0", 6) == 0) {
        metadata.exif.assign(
            reinterpret_cast<const char*>(marker_data + 6), marker_size - 6);
      }
    } else if (marker->marker == JPEG_APP0 + 2) {
      if (marker_size >= 14 &&
          std::memcmp(marker_data, "ICC_PROFILE\0", 12) == 0) {
        const int sequence = marker_data[12];
        const int total = marker_data[13];
        if (sequence >= 1 && sequence <= total) {
          if (static_cast<int>(icc_parts.size()) < total)
            icc_parts.resize(total);
          icc_parts[sequence - 1].assign(
              reinterpret_cast<const char*>(marker_data + 14),
              marker_size - 14);
        }
      }
    }
  }

  for (std::size_t i = 0; i < icc_parts.size(); ++i)
    metadata.icc += icc_parts[i];

  jpeg_destroy_decompress(&cinfo);
  return true;
}

}  // namespace


TEST_CASE("JPEG one-shot encodes a readable RGB image") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 1);
  RawTile source = tile;

  JPEGCompressor encoder(90);
  const unsigned int length = test_encoder::one_shot(encoder, tile);

  REQUIRE(length > 0);
  CHECK(tile.compressionType == ImageEncoding::JPEG);
  CHECK(tile.dataLength == length);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(length >= 2);
  CHECK(data[0] == 0xFF);
  CHECK(data[1] == 0xD8);

  JpegImage image;
  REQUIRE(decode_jpeg(data, length, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::mean_abs_diff_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) < 15.0);
}


TEST_CASE("JPEG CVT-style strips match one-shot output") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 2);
  RawTile one = tile;

  JPEGCompressor one_encoder(90);
  test_encoder::one_shot(one_encoder, one);

  JPEGCompressor cvt_encoder(90);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);

  JpegImage image;
  REQUIRE(decode_jpeg(buffer.data(), cvt_size, image));
  CHECK(image.width == 257);
  CHECK(image.height == 301);
  CHECK(image.channels == 3);
}


TEST_CASE("JPEG grayscale roundtrip") {
  RawTile tile = test_encoder::make_tile(129, 130, 1, 8, 3);
  RawTile source = tile;

  JPEGCompressor encoder(90);
  test_encoder::one_shot(encoder, tile);

  JpegImage image;
  REQUIRE(decode_jpeg(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  CHECK(image.width == 129);
  CHECK(image.height == 130);
  CHECK(image.channels == 1);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::mean_abs_diff_8(
            static_cast<const unsigned char*>(source.data), image.pixels.data(),
            source.dataLength) < 12.0);
}


TEST_CASE("JPEG CVT-style narrow image") {
  RawTile tile = test_encoder::make_uniform_tile(1, 1023, 3, 8, 128);
  RawTile one = tile;

  JPEGCompressor one_encoder(90);
  test_encoder::one_shot(one_encoder, one);

  JPEGCompressor cvt_encoder(90);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      cvt_encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(std::memcmp(buffer.data(), one.data, one.dataLength) == 0);
}


TEST_CASE("JPEG rejects unsupported input") {
  JPEGCompressor encoder(90);

  RawTile two_channels = test_encoder::make_tile(16, 16, 2, 8);
  CHECK_THROWS_AS(encoder.Compress(two_channels), std::string);

  RawTile sixteen_bit = test_encoder::make_tile(16, 16, 3, 16);
  CHECK_THROWS_AS(encoder.Compress(sixteen_bit), std::string);
}


TEST_CASE("JPEG quality changes output size") {
  RawTile low_tile = test_encoder::make_tile(257, 301, 3, 8, 4);
  RawTile high_tile = test_encoder::make_tile(257, 301, 3, 8, 4);

  JPEGCompressor low(40);
  JPEGCompressor high(95);
  test_encoder::one_shot(low, low_tile);
  test_encoder::one_shot(high, high_tile);

  CHECK(high_tile.dataLength > low_tile.dataLength);
}


TEST_CASE("JPEG embeds the ICC profile") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 10);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("icc", test_encoder::icc_profile());

  JPEGCompressor encoder(90);
  encoder.setMetadata(metadata);
  encoder.embedICCProfile(true);
  test_encoder::one_shot(encoder, tile);

  JpegMetadata embedded;
  REQUIRE(read_jpeg_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.icc == test_encoder::icc_profile());
}


TEST_CASE("JPEG embeds the XMP packet") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 11);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("xmp", test_encoder::xmp_packet());

  JPEGCompressor encoder(90);
  encoder.setMetadata(metadata);
  encoder.embedXMPMetadata(true);
  test_encoder::one_shot(encoder, tile);

  JpegMetadata embedded;
  REQUIRE(read_jpeg_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.xmp == test_encoder::xmp_packet());
}


TEST_CASE("JPEG embeds the EXIF payload") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 12);

  std::map<const std::string, const std::string> metadata;
  metadata.emplace("exif", test_encoder::exif_blob());

  JPEGCompressor encoder(90);
  encoder.setMetadata(metadata);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  JpegMetadata embedded;
  REQUIRE(read_jpeg_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, embedded));
  CHECK(embedded.exif == test_encoder::exif_blob());
}
