// Tests for the DeepZoom protocol handler in DeepZoom.cc.
//
// Both DeepZoom request phases are exercised in-process against a generated
// pyramid TIFF fixture: the .dzi XML descriptor and the tile requests of the
// form <image>_files/<level>/<x>_<y>.jpg. The test links against the object
// files from the main build, so run ./configure && make in the repository
// root first.
//
// Build and run with the Makefile in this directory:
//   make test_deepzoom
//   ./test_deepzoom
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

// Request a single DeepZoom tile and return its decoded JPEG dimensions
JpegInfo check_tile(ServerFixture& f, const std::string& request) {
  test_protocol::run_deepzoom(f, request);

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: image/jpeg") != std::string::npos);
  REQUIRE(test_protocol::is_jpeg(body));
  return test_protocol::jpeg_info(body);
}

}  // namespace


TEST_CASE("DeepZoom serves the .dzi XML descriptor") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  test_protocol::run_deepzoom(f, "test.tif.dzi");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: application/xml") != std::string::npos);
  CHECK(body.find("<Image xmlns=\"http://schemas.microsoft.com/deepzoom/"
                  "2008\"") != std::string::npos);
  CHECK(body.find("TileSize=\"64\"") != std::string::npos);
  CHECK(body.find("Overlap=\"0\"") != std::string::npos);
  CHECK(body.find("Format=\"jpg\"") != std::string::npos);
  CHECK(body.find("<Size Width=\"512\" Height=\"256\"/>") != std::string::npos);
  CHECK(f.response.imageSent());
}


TEST_CASE("DeepZoom descriptor reports exact non-tile-aligned sizes") {
  ServerFixture f;
  f.make_image("test.tif", 300, 200, 3);

  test_protocol::run_deepzoom(f, "test.tif.dzi");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(body.find("<Size Width=\"300\" Height=\"200\"/>") != std::string::npos);
  CHECK(body.find("TileSize=\"64\"") != std::string::npos);
}


TEST_CASE("DeepZoom tiles are served at each mapped resolution") {
  // A 512x256 pyramid with 3 levels requires ceil(log2(512)) = 9 DeepZoom
  // levels, of which only the top three map onto real resolutions:
  // DeepZoom level 7 -> IIP resolution 0, 8 -> 1 and 9 -> 2
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  JpegInfo info = check_tile(f, "test.tif_files/7/0_0.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 64);

  info = check_tile(f, "test.tif_files/8/1_0.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 64);

  info = check_tile(f, "test.tif_files/9/7_3.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 64);
}


TEST_CASE("DeepZoom edge tiles are cropped to the image bounds") {
  // 300x200 with 64x64 tiles: the last column is 44 pixels wide and the last
  // row 8 pixels high at full resolution
  ServerFixture f;
  f.make_image("test.tif", 300, 200, 3);

  JpegInfo info = check_tile(f, "test.tif_files/9/4_3.jpg");
  CHECK(info.width == 44);
  CHECK(info.height == 8);

  // At DeepZoom level 8 (150x100) the same edge tile is 22x36
  f.reset_view();
  f.reset_response();
  info = check_tile(f, "test.tif_files/8/2_1.jpg");
  CHECK(info.width == 22);
  CHECK(info.height == 36);
}


TEST_CASE("DeepZoom rejects invalid resolution levels") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  // Level 6 maps to resolution -1
  CHECK_THROWS_AS(
      test_protocol::run_deepzoom(f, "test.tif_files/6/0_0.jpg"),
      std::invalid_argument);

  // Levels beyond the full resolution are rejected too
  CHECK_THROWS_AS(
      test_protocol::run_deepzoom(f, "test.tif_files/99/0_0.jpg"),
      std::invalid_argument);
}
