// Tests for the OpenJPEG JPEG 2000 reader (OpenJPEGImage).
//
// Fixtures are generated at run time; see test_reader_utils.h.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "test_reader_utils.h"

#include "Logger.h"
#include "OpenJPEGImage.h"

#include <string>
#include <vector>

// Main.cc defines this global.  It is referenced by the reader logging paths,
// so provide it here when Main.o is not linked.
Logger logfile;

TEST_CASE("OpenJPEGImage reads JP2 metadata") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jp2");
  test_reader::write_jp2(path, 1024, 768, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();

  CHECK_FALSE(image.set());

  image.openImage();

  CHECK(image.set());
  CHECK(image.channels == 3);
  CHECK(image.bpc == 8);
  CHECK(image.colorspace == ColorSpace::sRGB);
  CHECK(image.numResolutions == 3);
  CHECK(image.image_widths.size() == 3);
  CHECK(image.image_widths[0] == 1024);
  CHECK(image.image_widths[1] == 512);
  CHECK(image.image_widths[2] == 256);
  CHECK(image.image_heights[0] == 768);
  CHECK(image.image_heights[1] == 384);
  CHECK(image.image_heights[2] == 192);
  CHECK(image.getTileWidth() == 256);
  CHECK(image.getTileHeight() == 256);
  CHECK(image.quality_layers == 1);
  CHECK(image.min.size() == 3);
  CHECK(image.max.size() == 3);
  CHECK(image.max[0] == 255.0f);
}

TEST_CASE("OpenJPEGImage returns exact full resolution pixels") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jp2");
  test_reader::write_jp2(path, 1024, 768, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  RawTile raw = image.getTile(0, 90, 2, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 256);
  CHECK(raw.channels == 3);
  CHECK(raw.bpc == 8);
  CHECK(raw.compressionType == ImageEncoding::RAW);
  // The OpenJPEG reader allocates the raw tile buffer but does not set
  // dataLength.
  CHECK(raw.capacity == 256u * 256u * 3u);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 1024, 768, 0) == 0);
}

TEST_CASE("OpenJPEGImage returns lower resolution tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jp2");
  test_reader::write_jp2(path, 1024, 768, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  // Resolution 1 is 512x384: a 2x2 tile grid.
  RawTile middle = image.getTile(0, 90, 1, 0, 0, ImageEncoding::RAW);
  CHECK(middle.width == 256);
  CHECK(middle.height == 256);
  CHECK(middle.channels == 3);
  CHECK(middle.capacity == 256u * 256u * 3u);
  CHECK(test_reader::count_mismatches_8(middle, 0, 0, 512, 384, 4) == 0);

  RawTile middle_bottom = image.getTile(0, 90, 1, 0, 3,
                                        ImageEncoding::RAW);
  CHECK(middle_bottom.width == 256);
  CHECK(middle_bottom.height == 128);
  CHECK(middle_bottom.capacity == 256u * 128u * 3u);
  CHECK(test_reader::count_mismatches_8(middle_bottom, 256, 256, 512, 384,
                                        4) == 0);

  // Resolution 0 is 256x192: a single tile.
  RawTile smallest = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(smallest.width == 256);
  CHECK(smallest.height == 192);
  CHECK(smallest.channels == 3);
  CHECK(smallest.capacity == 256u * 192u * 3u);
  CHECK(test_reader::count_mismatches_8(smallest, 0, 0, 256, 192, 4) == 0);
}

TEST_CASE("OpenJPEGImage crops edge tiles to the image bounds") {
  test_reader::TempDir dir;
  const std::string path = dir.file("edge.jp2");
  test_reader::write_jp2(path, 1000, 700, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  // 4x3 tiles: the last column is 232 pixels wide and the last row 188 high.
  RawTile right = image.getTile(0, 90, 2, 0, 3, ImageEncoding::RAW);
  CHECK(right.width == 232);
  CHECK(right.height == 256);
  CHECK(right.capacity == 232u * 256u * 3u);
  CHECK(test_reader::count_mismatches_8(right, 768, 0, 1000, 700, 0) == 0);

  RawTile bottom = image.getTile(0, 90, 2, 0, 8, ImageEncoding::RAW);
  CHECK(bottom.width == 256);
  CHECK(bottom.height == 188);
  CHECK(bottom.capacity == 256u * 188u * 3u);
  CHECK(test_reader::count_mismatches_8(bottom, 0, 512, 1000, 700, 0) == 0);

  RawTile corner = image.getTile(0, 90, 2, 0, 11, ImageEncoding::RAW);
  CHECK(corner.width == 232);
  CHECK(corner.height == 188);
  CHECK(corner.capacity == 232u * 188u * 3u);
  CHECK(test_reader::count_mismatches_8(corner, 768, 512, 1000, 700, 0) == 0);
}

TEST_CASE("OpenJPEGImage handles chroma-subsampled components") {
  test_reader::TempDir dir;
  const std::string path = dir.file("subsampled.jp2");
  test_reader::write_jp2(path, 1024, 768, 3, 8, 3, true, 2);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.channels == 3);
  CHECK(image.bpc == 8);

  auto check_region = [&](unsigned int ox, unsigned int oy,
                          unsigned int w, unsigned int h) {
    RawTile raw = image.getRegion(0, 90, 2, 0, ox, oy, w, h);
    CHECK(raw.width == w);
    CHECK(raw.height == h);
    CHECK(raw.channels == 3);
    CHECK(raw.bpc == 8);

    const unsigned char* data = static_cast<const unsigned char*>(raw.data);
    std::size_t mismatches = 0;
    for (unsigned int y = 0; y < h; ++y) {
      for (unsigned int x = 0; x < w; ++x) {
        for (unsigned int c = 0; c < 3; ++c) {
          const unsigned int sub = c == 0 ? 1 : 2;
          const unsigned int cw = (1024 + sub - 1) / sub;
          const unsigned int ch = (768 + sub - 1) / sub;
          const unsigned int comp_x0 = (ox + sub - 1) / sub;
          const unsigned int comp_y0 = (oy + sub - 1) / sub;
          const unsigned int sample_x = (ox + x) / sub;
          const unsigned int sample_y = (oy + y) / sub;
          // The buffer index is relative to the decode region, but the fixture
          // pattern is defined in absolute component coordinates.
          const unsigned int sx = sample_x > comp_x0 ? sample_x : comp_x0;
          const unsigned int sy = sample_y > comp_y0 ? sample_y : comp_y0;
          const unsigned int expected =
              test_reader::pattern_8(sx, sy, c, cw, ch);
          const unsigned int actual =
              data[(static_cast<std::size_t>(y) * w + x) * 3 + c];
          if (actual != expected) ++mismatches;
        }
      }
    }
    CHECK(mismatches == 0);
  };

  SUBCASE("origin at zero") {
    check_region(0, 0, 256, 192);
  }

  SUBCASE("odd non-zero origin") {
    check_region(257, 193, 256, 192);
  }
}


TEST_CASE("OpenJPEGImage decodes arbitrary regions") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jp2");
  test_reader::write_jp2(path, 1024, 768, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  RawTile region = image.getRegion(0, 90, 2, 0, 50, 30, 100, 80);
  CHECK(region.width == 100);
  CHECK(region.height == 80);
  CHECK(region.channels == 3);
  CHECK(region.bpc == 8);
  CHECK(region.capacity == 100u * 80u * 3u);
  CHECK(test_reader::count_mismatches_8(region, 50, 30, 1024, 768, 0) == 0);
}

TEST_CASE("OpenJPEGImage reads 16 bit JP2") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image16.jp2");
  test_reader::write_jp2(path, 512, 512, 3, 16, 2, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.channels == 3);
  CHECK(image.bpc == 16);
  CHECK(image.numResolutions == 2);
  CHECK(image.max.size() == 3);
  CHECK(image.max[0] == 65535.0f);

  RawTile raw = image.getTile(0, 90, 1, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 256);
  CHECK(raw.bpc == 16);
  CHECK(raw.capacity == 256u * 256u * 3u * 2u);
  CHECK(test_reader::count_mismatches_16(raw, 0, 0, 512, 512, 0) == 0);
}

TEST_CASE("OpenJPEGImage reads greyscale JP2") {
  test_reader::TempDir dir;
  const std::string path = dir.file("grey.jp2");
  test_reader::write_jp2(path, 512, 512, 1, 8, 2, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.channels == 1);
  CHECK(image.bpc == 8);
  CHECK(image.colorspace == ColorSpace::GREYSCALE);
  CHECK(image.numResolutions == 2);

  RawTile raw = image.getTile(0, 90, 1, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 256);
  CHECK(raw.channels == 1);
  CHECK(raw.capacity == 256u * 256u);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 512, 512, 0) == 0);
}

TEST_CASE("OpenJPEGImage synthesizes virtual resolution levels") {
  test_reader::TempDir dir;
  const std::string path = dir.file("virtual.jp2");
  // Only the full resolution is encoded; the reader must synthesize the
  // smaller level needed to fit the 256 pixel tile size.
  test_reader::write_jp2(path, 512, 512, 3, 8, 1, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.numResolutions == 2);
  CHECK(image.image_widths[0] == 512);
  CHECK(image.image_widths[1] == 256);
  CHECK(image.image_heights[0] == 512);
  CHECK(image.image_heights[1] == 256);

  RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 256);
  CHECK(raw.channels == 3);
  CHECK(raw.capacity == 256u * 256u * 3u);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 512, 512, 0, false,
                                        2) == 0);
}

TEST_CASE("OpenJPEGImage exposes resolutions down to a single tile") {
  test_reader::TempDir dir;
  const std::string path = dir.file("small.jp2");
  // The full resolution already fits into one tile, so only that level is
  // exposed even though the codestream contains three resolution levels.
  test_reader::write_jp2(path, 256, 192, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.numResolutions == 1);
  CHECK(image.image_widths.size() == 3);

  RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(raw.width == 256);
  CHECK(raw.height == 192);
  CHECK(raw.capacity == 256u * 192u * 3u);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 256, 192, 0) == 0);
}

TEST_CASE("OpenJPEGImage rejects invalid resolutions and tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("image.jp2");
  test_reader::write_jp2(path, 1024, 768, 3, 8, 3, true);

  OpenJPEGImage image(path);
  image.Initialise();
  image.openImage();

  CHECK_THROWS_AS(image.getTile(0, 90, image.numResolutions, 0, 0,
                                ImageEncoding::RAW),
                  file_error);
  CHECK_THROWS_AS(image.getTile(0, 90, 0, 0, 999, ImageEncoding::RAW),
                  file_error);
}
