// Tests for the Zoomify protocol handler in Zoomify.cc.
//
// Both Zoomify request phases are exercised in-process against a generated
// pyramid TIFF fixture: the ImageProperties.xml descriptor and the tile
// requests of the form TileGroup0/<r>-<x>-<y>.jpg. The fixture pyramid has 5
// levels, of which the two smallest fit within a single 64x64 tile and are
// therefore discarded by the handler. The test links against the object
// files from the main build, so run ./configure && make in the repository
// root first.
//
// Build and run with the Makefile in this directory:
//   make test_zoomify
//   ./test_zoomify
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "test_protocol_utils.h"

// Main.cc defines this global. It is referenced by the logging paths in the
// task handlers, so provide it here when Main.o is not linked.
Logger logfile;

namespace {

using test_protocol::JpegInfo;
using test_protocol::ServerFixture;

// Fixture: 512x256 with 5 levels (down to 32x16) and 64x64 tiles. Levels 3
// and 4 fit inside a single tile, so Zoomify discards one of them and maps
// Zoomify level r onto IIP resolution r + 1.
const unsigned int fixture_levels = 5;

// Request a single Zoomify tile and return its decoded JPEG dimensions
JpegInfo check_tile(ServerFixture& f, const std::string& request) {
  test_protocol::run_zoomify(f, request);

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: image/jpeg") != std::string::npos);
  REQUIRE(test_protocol::is_jpeg(body));
  return test_protocol::jpeg_info(body);
}

}  // namespace


TEST_CASE("Zoomify serves the ImageProperties.xml descriptor") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, fixture_levels);

  test_protocol::run_zoomify(f, "test.tif/ImageProperties.xml");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: application/xml") != std::string::npos);
  CHECK(body.find("<IMAGE_PROPERTIES WIDTH=\"512\" HEIGHT=\"256\"") !=
        std::string::npos);
  // 43 tiles: 1 + 32 (512x256) + 8 (256x128) + 2 (128x64)
  CHECK(body.find("NUMTILES=\"43\"") != std::string::npos);
  CHECK(body.find("NUMIMAGES=\"1\"") != std::string::npos);
  CHECK(body.find("VERSION=\"1.8\"") != std::string::npos);
  CHECK(body.find("TILESIZE=\"64\"") != std::string::npos);
  CHECK(f.response.imageSent());
}


TEST_CASE("Zoomify maps levels past the discarded resolutions") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, fixture_levels);

  // Zoomify level 0 maps to IIP resolution 1, the 64x32 level whose single
  // tile is cropped to the image height
  JpegInfo info = check_tile(f, "test.tif/TileGroup0/0-0-0.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 32);

  // Zoomify level 2 maps to IIP resolution 3, the 256x128 level
  info = check_tile(f, "test.tif/TileGroup0/2-1-0.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 64);

  // Zoomify level 3 maps to the full resolution 512x256 level
  info = check_tile(f, "test.tif/TileGroup0/3-7-3.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 64);
}


TEST_CASE("Zoomify rejects invalid resolution levels") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, fixture_levels);

  // Level 4 maps to IIP resolution 5, which does not exist
  CHECK_THROWS_AS(
      test_protocol::run_zoomify(f, "test.tif/TileGroup0/4-0-0.jpg"),
      std::invalid_argument);
}


TEST_CASE("Zoomify out-of-range tile numbers are rejected by the decoder") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, fixture_levels);

  // The full resolution level has 4x8 = 32 tiles; tile index 40 does not
  // exist and the decoder must reject it rather than read out of bounds
  CHECK_THROWS_AS(
      test_protocol::run_zoomify(f, "test.tif/TileGroup0/3-0-5.jpg"),
      file_error);
}
