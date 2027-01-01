// Tests for the baseline JPEG reader (JPEGImage).
//
// Fixtures are generated at run time; see test_reader_utils.h.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "test_reader_utils.h"

#include "JPEGImage.h"
#include "Logger.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

// Main.cc defines this global.  It is referenced by the reader logging paths,
// so provide it here when Main.o is not linked.
Logger logfile;

namespace {

bool tile_metadata_ok(const RawTile& tile, unsigned int res, unsigned int w,
                      unsigned int h, unsigned int channels) {
  return tile.width == w && tile.height == h &&
         tile.channels == channels && tile.bpc == 8 &&
         tile.resolution == static_cast<int>(res) &&
         tile.compressionType == ImageEncoding::RAW && tile.data != NULL &&
         tile.dataLength == static_cast<std::size_t>(w) * h * channels;
}

bool same_image_identity(const RawTile& a, const RawTile& b) {
  return a.filename == b.filename && a.timestamp == b.timestamp &&
         a.hSequence == b.hSequence && a.vSequence == b.vSequence;
}

bool matches_manual_samples(const RawTile& actual, const RawTile& reference,
                            unsigned int factor) {
  const unsigned char* a = static_cast<const unsigned char*>(actual.data);
  const unsigned char* r =
      static_cast<const unsigned char*>(reference.data);
  for (unsigned int y = 0; y < actual.height; ++y) {
    for (unsigned int x = 0; x < actual.width; ++x) {
      const std::size_t ai =
          (static_cast<std::size_t>(y) * actual.width + x) *
          actual.channels;
      const std::size_t ri =
          (static_cast<std::size_t>(y) * factor * reference.width +
           static_cast<std::size_t>(x) * factor) *
          reference.channels;
      for (unsigned int c = 0; c < actual.channels; ++c)
        if (a[ai + c] != r[ri + c]) return false;
    }
  }
  return true;
}

void check_manual_region(JPEGImage& image, unsigned int res,
                         unsigned int native, unsigned int x, unsigned int y,
                         unsigned int w, unsigned int h, bool tile_request,
                         unsigned int tile_number, bool repeat) {
  const unsigned int factor = 1u << (image.getNativeResolution(res) - 3);
  const unsigned int channels = image.getNumChannels();

  RawTile reference =
      image.getRegion(0, 90, native, 0, x * factor, y * factor,
                      w * factor, h * factor);
  REQUIRE(tile_metadata_ok(reference, native, w * factor, h * factor,
                           channels));

  RawTile actual =
      tile_request
          ? image.getTile(0, 90, res, 0, tile_number)
          : image.getRegion(0, 90, res, 0, x, y, w, h);
  REQUIRE(tile_metadata_ok(actual, res, w, h, channels));
  CHECK(same_image_identity(actual, reference));
  CHECK(matches_manual_samples(actual, reference, factor));

  if (repeat) {
    RawTile repeated = image.getRegion(0, 90, res, 0, x, y, w, h);
    REQUIRE(tile_metadata_ok(repeated, res, w, h, channels));
    CHECK(matches_manual_samples(repeated, reference, factor));
  }
}

void check_manual_resolutions(const std::string& path) {
  JPEGImage image(path);
  image.Initialise();
  image.openImage();

  REQUIRE(image.getNumResolutions() >= 7);
  const unsigned int native = image.getNumResolutions() - 4;
  unsigned int factors = 0;

  for (unsigned int res = 0; res < native; ++res) {
    const unsigned int factor = 1u << (image.getNativeResolution(res) - 3);
    factors |= factor;
    const unsigned int w = image.getImageWidth(res);
    const unsigned int h = image.getImageHeight(res);
    REQUIRE(w > 0);
    REQUIRE(h > 0);

    // Full resolution path, plus an unaligned region that exercises the left
    // crop offset and a repeated read after a native-resolution decode.
    check_manual_region(image, res, native, 0, 0, w, h, false, 0, false);
    const unsigned int x = std::min(3u, w - 1);
    const unsigned int y = std::min(1u, h - 1);
    check_manual_region(image, res, native, x, y,
                        std::min(127u, w - x), std::min(13u, h - y),
                        false, 0, res == 0);

    // Bottom-right corner and the last tile exercise edge clipping/offsets.
    check_manual_region(image, res, native, w - 1, h - 1, 1, 1,
                        false, 0, false);
    const unsigned int tw = image.getTileWidth(res);
    const unsigned int th = image.getTileHeight(res);
    const unsigned int nx = (w + tw - 1) / tw;
    const unsigned int ny = (h + th - 1) / th;
    const unsigned int tx = (nx - 1) * tw;
    const unsigned int ty = (ny - 1) * th;
    check_manual_region(image, res, native, tx, ty, w - tx, h - ty,
                        true, nx * ny - 1, false);
  }

  CHECK((factors & 14u) == 14u);
}

}  // namespace

TEST_CASE("JPEGImage reads baseline JPEG metadata") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jpg");
  test_reader::write_jpeg(path, 512, 384, 3, 100);

  JPEGImage image(path);
  image.Initialise();

  CHECK_FALSE(image.set());

  image.openImage();

  CHECK(image.set());
  CHECK(image.channels == 3);
  CHECK(image.bpc == 8);
  CHECK(image.colorspace == ColorSpace::sRGB);
  CHECK(image.numResolutions == 2);
  CHECK(image.image_widths.size() == 2);
  CHECK(image.image_widths[0] == 512);
  CHECK(image.image_widths[1] == 256);
  CHECK(image.image_heights[0] == 384);
  CHECK(image.image_heights[1] == 192);
  CHECK(image.getTileWidth() == 256);
  CHECK(image.getTileHeight() == 256);
  CHECK(image.min.size() == 3);
  CHECK(image.max.size() == 3);
  CHECK(image.max[0] == 255.0f);
}

TEST_CASE("JPEGImage returns full resolution tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jpg");
  test_reader::write_jpeg(path, 512, 384, 3, 100);

  JPEGImage image(path);
  image.Initialise();
  image.openImage();

  const unsigned int resolution = image.numResolutions - 1;

  RawTile top_left = image.getTile(0, 90, resolution, 0, 0,
                                   ImageEncoding::RAW);
  CHECK(top_left.width == 256);
  CHECK(top_left.height == 256);
  CHECK(top_left.channels == 3);
  CHECK(top_left.bpc == 8);
  CHECK(top_left.capacity == 256u * 256u * 3u);
  CHECK(top_left.dataLength == 256u * 256u * 3u);
  CHECK(test_reader::count_mismatches_8(top_left, 0, 0, 512, 384, 12) == 0);

  RawTile top_right = image.getTile(0, 90, resolution, 0, 1,
                                    ImageEncoding::RAW);
  CHECK(top_right.width == 256);
  CHECK(top_right.height == 256);
  CHECK(test_reader::count_mismatches_8(top_right, 256, 0, 512, 384,
                                        12) == 0);

  RawTile bottom_left = image.getTile(0, 90, resolution, 0, 2,
                                      ImageEncoding::RAW);
  CHECK(bottom_left.width == 256);
  CHECK(bottom_left.height == 128);
  CHECK(test_reader::count_mismatches_8(bottom_left, 0, 256, 512, 384,
                                        12) == 0);

  RawTile bottom_right = image.getTile(0, 90, resolution, 0, 3,
                                       ImageEncoding::RAW);
  CHECK(bottom_right.width == 256);
  CHECK(bottom_right.height == 128);
  CHECK(test_reader::count_mismatches_8(bottom_right, 256, 256, 512, 384,
                                        12) == 0);
}

TEST_CASE("JPEGImage returns the smallest virtual resolution") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jpg");
  test_reader::write_jpeg(path, 512, 384, 3, 100);

  JPEGImage image(path);
  image.Initialise();
  image.openImage();

  RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 192);
  CHECK(raw.channels == 3);
  CHECK(raw.bpc == 8);
  CHECK(raw.capacity == 256u * 192u * 3u);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 256, 192, 8) == 0);
}

TEST_CASE("JPEGImage decodes arbitrary regions") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jpg");
  test_reader::write_jpeg(path, 512, 384, 3, 100);

  JPEGImage image(path);
  image.Initialise();
  image.openImage();

  const unsigned int resolution = image.numResolutions - 1;
  RawTile region = image.getRegion(0, 90, resolution, 0, 100, 50, 200, 150);

  CHECK(region.width == 200);
  CHECK(region.height == 150);
  CHECK(region.channels == 3);
  CHECK(region.bpc == 8);
  CHECK(region.capacity == 200u * 150u * 3u);
  CHECK(test_reader::count_mismatches_8(region, 100, 50, 512, 384, 12) == 0);
}

TEST_CASE("JPEGImage rejects invalid resolutions and tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jpg");
  test_reader::write_jpeg(path, 512, 384, 3, 100);

  JPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK_THROWS_AS(image.getTile(0, 90, image.numResolutions, 0, 0,
                                ImageEncoding::RAW),
                  file_error);
  CHECK_THROWS_AS(image.getTile(0, 90, 0, 0, 999, ImageEncoding::RAW),
                  file_error);
}

TEST_CASE("JPEGImage reads greyscale JPEG") {
  test_reader::TempDir dir;
  const std::string path = dir.file("grey.jpg");
  test_reader::write_jpeg(path, 256, 192, 1, 100);

  JPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.channels == 1);
  CHECK(image.bpc == 8);
  CHECK(image.colorspace == ColorSpace::GREYSCALE);
  CHECK(image.numResolutions == 1);
  CHECK(image.image_widths[0] == 256);
  CHECK(image.image_heights[0] == 192);

  RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 192);
  CHECK(raw.channels == 1);
  CHECK(raw.capacity == 256u * 192u);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 256, 192, 8) == 0);
}

TEST_CASE("JPEGImage rejects a corrupt JPEG") {
  test_reader::TempDir dir;
  const std::string path = dir.file("corrupt.jpg");

  // Valid JPEG SOI and a truncated JFIF header.
  const unsigned char header[] = {
      0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F',
      'I',  'F',  0x00, 0x01, 0x00, 0x00};
  std::FILE* file = std::fopen(path.c_str(), "wb");
  REQUIRE(file != NULL);
  std::fwrite(header, 1, sizeof(header), file);
  std::fclose(file);

  JPEGImage image(path);
  image.Initialise();

  CHECK_THROWS_AS(image.openImage(), file_error);
}

TEST_CASE("JPEGImage manual downscaling matches native decoding for colour") {
  test_reader::TempDir dir;
  const std::string path = dir.file("subsampled.jpg");
  // 4:1:1 subsampling and a noisy pattern catch horizontal sampling/offset
  // errors in the manual downsampling path.
  test_reader::write_jpeg(path, 8227, 131, 3, 85, 4, 1, false, true);
  check_manual_resolutions(path);
}

TEST_CASE(
    "JPEGImage manual downscaling matches native decoding for greyscale") {
  test_reader::TempDir dir;
  const std::string path = dir.file("progressive.jpg");
  // Tall progressive image covers vertical tiles and progressive scanlines.
  test_reader::write_jpeg(path, 131, 8227, 1, 85, 1, 1, true, true);
  check_manual_resolutions(path);
}
