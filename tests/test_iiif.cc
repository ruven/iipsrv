// Tests for the IIIF protocol handler in IIIF.cc.
//
// Requests are served in-process against a generated pyramid TIFF fixture:
// URL parsing, FIF image loading, region/size/rotation/quality handling,
// format and bit depth negotiation, and the info.json image services are all
// exercised end to end. The test links against the object files from the
// main build, so run ./configure && make in the repository root first.
//
// Build and run with the Makefile in this directory:
//   make test_iiif
//   ./test_iiif
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "test_protocol_utils.h"

#include <functional>
#include <sstream>
#include <string>

// Main.cc defines this global. It is referenced by the logging paths in the
// task handlers, so provide it here when Main.o is not linked.
Logger logfile;

namespace {

using test_protocol::JpegInfo;
using test_protocol::ServerFixture;
using test_protocol::TiffImage;

// Compare every decoded pixel against the fixture pattern, mapping each
// output coordinate to its source coordinate first (for flip and rotation).
std::size_t count_mismatches(
    const TiffImage& image, unsigned int source_w, unsigned int source_h,
    const std::function<void(unsigned int, unsigned int, unsigned int&,
                             unsigned int&)>& map) {
  std::size_t mismatches = 0;
  for (unsigned int y = 0; y < image.height; ++y) {
    for (unsigned int x = 0; x < image.width; ++x) {
      unsigned int sx = 0;
      unsigned int sy = 0;
      map(x, y, sx, sy);
      for (int c = 0; c < image.channels; ++c) {
        const unsigned int expected =
            test_reader::pattern_8(sx, sy, c, source_w, source_h);
        const unsigned int actual =
            image.pixels[(static_cast<std::size_t>(y) * image.width + x) *
                             image.channels +
                         c];
        if (actual != expected) ++mismatches;
      }
    }
  }
  return mismatches;
}

// Fetch the JPEG body of a request and check its dimensions
JpegInfo check_jpeg(ServerFixture& f, const std::string& request) {
  test_protocol::run_iiif(f, request);
  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::is_jpeg(body));
  CHECK(header.find("Content-Type: image/jpeg") != std::string::npos);
  return test_protocol::jpeg_info(body);
}

// Capture logfile output for the lifetime of the object
class LogCapture {
 public:
  LogCapture() : previous_(logfile.rdbuf(stream_.rdbuf())) {}
  ~LogCapture() { logfile.rdbuf(previous_); }
  std::string str() const { return stream_.str(); }
  void clear() {
    stream_.str("");
    stream_.clear();
  }

 private:
  std::ostringstream stream_;
  std::streambuf* previous_;
};

}  // namespace


TEST_CASE("IIIF bare identifier redirects to info.json") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  test_protocol::run_iiif(f, "test.tif");

  const std::string& raw = f.out.data;
  CHECK(raw.find("Status: 303 See Other") != std::string::npos);
  CHECK(raw.find("Location: //example.org/fcgi/iipsrv.fcgi/info.json") !=
        std::string::npos);
  CHECK(f.response.imageSent());
}


TEST_CASE("IIIF rejects requests without enough parameters") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  CHECK_THROWS_AS(test_protocol::run_iiif(f, "test.tif/full"),
                  std::invalid_argument);
  CHECK_THROWS_AS(test_protocol::run_iiif(f, "test.tif/full/full/0"),
                  std::invalid_argument);
}


TEST_CASE("IIIF info.json describes a version 3 image service") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  f.session.headers["REQUEST_URI"] = "/fcgi/iipsrv.fcgi/info.json";

  test_protocol::run_iiif(f, "test.tif/info.json");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));

  CHECK(header.find("Content-Type: application/ld+json") != std::string::npos);
  CHECK(body.find("\"@context\" : \"http://iiif.io/api/image/3/context.json\"") !=
        std::string::npos);
  CHECK(body.find("\"protocol\" : \"http://iiif.io/api/image\"") !=
        std::string::npos);
  CHECK(body.find("\"width\" : 512") != std::string::npos);
  CHECK(body.find("\"height\" : 256") != std::string::npos);
  CHECK(body.find("\"id\" : \"http://example.org/fcgi/iipsrv.fcgi\"") !=
        std::string::npos);
  CHECK(body.find("\"type\": \"ImageService3\"") != std::string::npos);
  CHECK(body.find("\"maxWidth\" : 5000") != std::string::npos);
  CHECK(body.find("\"maxHeight\" : 5000") != std::string::npos);
  CHECK(body.find("\"extraQualities\": [\"color\",\"gray\",\"bitonal\"]") !=
        std::string::npos);
  CHECK(body.find("\"extraFormats\": [\"tif\"") != std::string::npos);
  CHECK(body.find("\"extraFeatures\": [\"regionByPct\",\"sizeByPct\","
                  "\"sizeByConfinedWh\",\"sizeUpscaling\",\"rotationBy90s\","
                  "\"mirroring\"]") != std::string::npos);

  // Tiles and available sizes
  CHECK(body.find("\"width\" : 64, \"height\" : 64") != std::string::npos);
  CHECK(body.find("\"scaleFactors\" : [ 1, 2, 4 ]") != std::string::npos);
  CHECK(body.find("{ \"width\" : 128, \"height\" : 64 }") != std::string::npos);
  CHECK(body.find("{ \"width\" : 256, \"height\" : 128 }") != std::string::npos);

#ifdef HAVE_PNG
  CHECK(body.find("\"profile\" : \"level2\"") != std::string::npos);
#else
  CHECK(body.find("\"profile\" : \"level1\"") != std::string::npos);
#endif

  // Extension qualities must not be advertised when disabled
  CHECK(body.find("\"negative\"") == std::string::npos);
  CHECK(f.response.imageSent());
}


TEST_CASE("IIIF info.json describes a version 2 image service") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  f.session.headers["REQUEST_URI"] = "/fcgi/iipsrv.fcgi/info.json";
  IIIF::version = 2;

  test_protocol::run_iiif(f, "test.tif/info.json");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));

  CHECK(body.find("\"@context\" : \"http://iiif.io/api/image/2/context.json\"") !=
        std::string::npos);
  CHECK(body.find("\"@id\" : \"http://example.org/fcgi/iipsrv.fcgi\"") !=
        std::string::npos);
  CHECK(body.find("\"profile\" : [") != std::string::npos);
  CHECK(body.find("\"formats\" : [\"jpg\",\"png\",\"tif\"") != std::string::npos);
  CHECK(body.find("\"qualities\" : [\"native\",\"color\",\"gray\",\"bitonal\"]") !=
        std::string::npos);
  CHECK(body.find("\"supports\" : [\"regionByPct\",\"regionSquare\",\"max\","
                  "\"sizeByConfinedWh\",\"sizeByForcedWh\",\"sizeByWh\","
                  "\"sizeAboveFull\",\"rotationBy90s\",\"mirroring\"]") !=
        std::string::npos);
  CHECK(body.find("\"maxWidth\" : 5000") != std::string::npos);
  CHECK(body.find("\"maxHeight\" : 5000") != std::string::npos);
}


TEST_CASE("IIIF info.json rounds tile scale factors (issue 297)") {
  ServerFixture f;
  // Ceil-halved pyramid: 31 -> 16 -> 8 -> 4 -> 2 -> 1
  test_reader::write_level_pyramid_tiff(
      f.dir.file("ceil.tif"), {31, 16, 8, 4, 2, 1}, {31, 16, 8, 4, 2, 1},
      16, 16, 3, 8);
  f.session.headers["REQUEST_URI"] = "/fcgi/iipsrv.fcgi/ceil.tif/info.json";

  test_protocol::run_iiif(f, "ceil.tif/info.json");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(body.find("\"width\" : 31") != std::string::npos);
  CHECK(body.find("\"height\" : 31") != std::string::npos);
  CHECK(body.find("\"scaleFactors\" : [ 1, 2, 4, 8, 16, 31 ]") !=
        std::string::npos);
}


TEST_CASE("IIIF info.json honours the X-IIIF-ID header") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  f.session.headers["HTTP_X_IIIF_ID"] = "http://example.org/iiif/custom-id";

  test_protocol::run_iiif(f, "test.tif/info.json");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(body.find("\"id\" : \"http://example.org/iiif/custom-id\"") !=
        std::string::npos);
}


TEST_CASE("IIIF info.json negotiates the version through the Accept header") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  f.session.headers["HTTP_ACCEPT"] =
      "application/ld+json,profile=\"http://iiif.io/api/image/2/"
      "context.json\"";

  test_protocol::run_iiif(f, "test.tif/info.json");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));

  // Version 2 layout was requested through content negotiation, so the
  // response must not be publicly cacheable
  CHECK(body.find("\"@context\" : \"http://iiif.io/api/image/2/context.json\"") !=
        std::string::npos);
  CHECK(header.find("Cache-Control: private") != std::string::npos);
}


TEST_CASE("IIIF image requests negotiate the version through Accept (issue 187)") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  IIIF::version = 2;
  f.session.headers["HTTP_ACCEPT"] =
      "application/ld+json;profile=\"http://iiif.io/api/image/3/"
      "context.json\"";

  // The v3 context in Accept enables ^ size parsing and upscaling even when
  // the configured default version is v2.
  JpegInfo info = check_jpeg(f, "test.tif/full/^300,/0/default.jpg");
  CHECK(info.width == 300);
  CHECK(info.height == 150);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/^1024,/0/default.jpg");
  CHECK(info.width == 1024);
  CHECK(info.height == 512);

  // Without the Accept header, the default v2 parser does not understand ^
  ServerFixture f2;
  f2.make_image("test.tif", 512, 256, 3);
  IIIF::version = 2;
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f2, "test.tif/full/^300,/0/default.jpg"),
      std::invalid_argument);
}


TEST_CASE("IIIF info.json includes extra info fields and rights") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  IIIF::extra_info = "\"attribution\" : \"Test attribution\"";
  f.session.headers["COPYRIGHT"] = "http://example.org/license";

  test_protocol::run_iiif(f, "test.tif/info.json");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(body.find("\"attribution\" : \"Test attribution\"") != std::string::npos);
  CHECK(body.find("\"rights\": \"http://example.org/license\"") !=
        std::string::npos);

  // Version 2 uses the "license" field name instead
  ServerFixture f2;
  f2.make_image("test.tif", 512, 256, 3);
  IIIF::version = 2;
  f2.session.headers["COPYRIGHT"] = "http://example.org/license";
  test_protocol::run_iiif(f2, "test.tif/info.json");
  REQUIRE(test_protocol::split_response(f2, header, body));
  CHECK(body.find("\"license\": \"http://example.org/license\"") !=
        std::string::npos);
}


TEST_CASE("IIIF full image request returns a full resolution JPEG") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  const JpegInfo info = check_jpeg(f, "test.tif/full/full/0/default.jpg");

  CHECK(info.width == 512);
  CHECK(info.height == 256);
  CHECK(info.components == 3);
  CHECK(f.response.imageSent());
}


TEST_CASE("IIIF strips query suffixes from the quality/format (issue 145)") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  JpegInfo info =
      check_jpeg(f, "test.tif/full/90,/0/default.jpg?t=1520258543365");
  CHECK(info.width == 90);
  CHECK(info.height == 45);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/full/0/default.jpg?download=true");
  CHECK(info.width == 512);
  CHECK(info.height == 256);
}


TEST_CASE("IIIF requests are case insensitive") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  const JpegInfo info = check_jpeg(f, "test.tif/FULL/FULL/0/DEFAULT.JPG");

  CHECK(info.width == 512);
  CHECK(info.height == 256);
}


TEST_CASE("IIIF absolute image paths are accepted as identifiers") {
  ServerFixture f;
  // Mirror a server without FILESYSTEM_PREFIX: the identifier is the
  // absolute path of the image on the server
  FIF::filesystem_prefix.clear();
  const std::string path = f.dir.file("absolute.tif");
  test_reader::write_pyramid_tiff(path, 512, 256, 3, 64, 64, 3, 8);

  const JpegInfo info =
      check_jpeg(f, path + "/full/full/0/default.jpg");

  CHECK(info.width == 512);
  CHECK(info.height == 256);
}


TEST_CASE("IIIF pixel region requests are lossless for TIFF output") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  test_protocol::run_iiif(f, "test.tif/128,64,256,128/full/0/default.tif");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: image/tiff") != std::string::npos);

  TiffImage image;
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.width == 256);
  CHECK(image.height == 128);
  CHECK(image.channels == 3);
  CHECK(image.bit_depth == 8);

  // The region must be bit exact: no resampling takes place
  CHECK(count_mismatches(image, 512, 256,
                         [](unsigned int x, unsigned int y, unsigned int& sx,
                            unsigned int& sy) {
                           sx = 128 + x;
                           sy = 64 + y;
                         }) == 0);
}


TEST_CASE("IIIF region sizes are rounded rather than truncated (issue 304)") {
  ServerFixture f;
  f.make_image("test.tif", 300, 200, 3);

  test_protocol::run_iiif(f, "test.tif/50,20,49,30/max/0/default.tif");

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  TiffImage image;
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.width == 49);
  CHECK(image.height == 30);
  CHECK(count_mismatches(image, 300, 200,
                         [](unsigned int x, unsigned int y, unsigned int& sx,
                            unsigned int& sy) {
                           sx = 50 + x;
                           sy = 20 + y;
                         }) == 0);
}


TEST_CASE("IIIF percentage and square regions") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  // pct:25,25,50,50 is the same 256x128 region as 128,64,256,128
  JpegInfo info = check_jpeg(f, "test.tif/pct:25,25,50,50/full/0/default.jpg");
  CHECK(info.width == 256);
  CHECK(info.height == 128);

  // A centered square region on a landscape image
  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/square/full/0/default.jpg");
  CHECK(info.width == 256);
  CHECK(info.height == 256);
}


TEST_CASE("IIIF rejects malformed regions") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/bad,0,1,1/full/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/0,0,10/full/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/0,0,0,0/full/0/default.jpg"),
      std::invalid_argument);
}


TEST_CASE("IIIF clamps regions larger than the image") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  // 600x300 exceeds the image, so the region is clamped to the full image
  const JpegInfo info =
      check_jpeg(f, "test.tif/0,0,600,300/full/0/default.jpg");

  CHECK(info.width == 512);
  CHECK(info.height == 256);
}


TEST_CASE("IIIF size parameter forms") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  JpegInfo info = check_jpeg(f, "test.tif/full/256,/0/default.jpg");
  CHECK(info.width == 256);
  CHECK(info.height == 128);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/,64/0/default.jpg");
  CHECK(info.width == 128);
  CHECK(info.height == 64);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/pct:50/0/default.jpg");
  CHECK(info.width == 256);
  CHECK(info.height == 128);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/max/0/default.jpg");
  CHECK(info.width == 512);
  CHECK(info.height == 256);

  // An explicit "w,h" request does not need to preserve the aspect ratio
  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/64,64/0/default.jpg");
  CHECK(info.width == 64);
  CHECK(info.height == 64);
}


TEST_CASE("IIIF confined size requests preserve the aspect ratio") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  // "!w,h" must fit within the box while keeping the aspect ratio
  JpegInfo info = check_jpeg(f, "test.tif/full/!32,32/0/default.jpg");
  CHECK(info.width == 32);
  CHECK(info.height == 16);

  // A confined box larger than the image is clamped to the image size rather
  // than rejected (issue #271, IIIF Image API 3.0 section 4.2)
  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/!4096,4096/0/default.jpg");
  CHECK(info.width == 512);
  CHECK(info.height == 256);
}


TEST_CASE("IIIF upscaling requires the ^ prefix in version 3") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  JpegInfo info = check_jpeg(f, "test.tif/full/^1024,512/0/default.jpg");
  CHECK(info.width == 1024);
  CHECK(info.height == 512);

  // Without ^, an upscale request is an error in version 3
  f.reset_view();
  f.reset_response();
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/1024,512/0/default.jpg"),
      std::invalid_argument);

  // Version 2 has no ^ syntax, so upscaling is simply allowed
  ServerFixture f2;
  f2.make_image("test.tif", 512, 256, 3);
  IIIF::version = 2;
  const JpegInfo info2 = check_jpeg(f2, "test.tif/full/1024,512/0/default.jpg");
  CHECK(info2.width == 1024);
  CHECK(info2.height == 512);
}


TEST_CASE("IIIF rejects invalid size requests") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/64/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/0,64/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/64,0/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/pct:0/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/pct:abc/0/default.jpg"),
      std::invalid_argument);
}


TEST_CASE("IIIF rejects negative size values (issue 201)") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/!-2,-3/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/-2,100/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/100,-3/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/-10,/0/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/,-10/0/default.jpg"),
      std::invalid_argument);
}


TEST_CASE("IIIF rotation swaps dimensions for 90 degree rotations") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  JpegInfo info = check_jpeg(f, "test.tif/full/full/90/default.jpg");
  CHECK(info.width == 256);
  CHECK(info.height == 512);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/full/270/default.jpg");
  CHECK(info.width == 256);
  CHECK(info.height == 512);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/full/360/default.jpg");
  CHECK(info.width == 512);
  CHECK(info.height == 256);

  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/45/default.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/abc/default.jpg"),
      std::invalid_argument);
}


TEST_CASE("IIIF mirror and 180 degree rotation are bit exact for TIFF") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  std::string header;
  std::string body;
  TiffImage image;

  // Mirror (horizontal flip)
  test_protocol::run_iiif(f, "test.tif/full/full/!0/default.tif");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.width == 512);
  CHECK(image.height == 256);
  CHECK(count_mismatches(image, 512, 256,
                         [](unsigned int x, unsigned int y, unsigned int& sx,
                            unsigned int& sy) {
                           sx = 511 - x;
                           sy = y;
                         }) == 0);

  // 180 degree rotation
  f.reset_view();
  f.reset_response();
  test_protocol::run_iiif(f, "test.tif/full/full/180/default.tif");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.width == 512);
  CHECK(image.height == 256);
  CHECK(count_mismatches(image, 512, 256,
                         [](unsigned int x, unsigned int y, unsigned int& sx,
                            unsigned int& sy) {
                           sx = 511 - x;
                           sy = 255 - y;
                         }) == 0);

  // Mirror plus 180 is a vertical flip
  f.reset_view();
  f.reset_response();
  test_protocol::run_iiif(f, "test.tif/full/full/!180/default.tif");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(count_mismatches(image, 512, 256,
                         [](unsigned int x, unsigned int y, unsigned int& sx,
                            unsigned int& sy) {
                           sx = x;
                           sy = 255 - y;
                         }) == 0);
}


TEST_CASE("IIIF quality parameter selects the output channels") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  JpegInfo info = check_jpeg(f, "test.tif/full/full/0/color.jpg");
  CHECK(info.components == 3);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/full/0/native.jpg");
  CHECK(info.components == 3);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/full/0/gray.jpg");
  CHECK(info.components == 1);

  f.reset_view();
  f.reset_response();
  info = check_jpeg(f, "test.tif/full/full/0/bitonal.jpg");
  CHECK(info.components == 1);

  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/0/unknown.jpg"),
      std::invalid_argument);
}


TEST_CASE("IIIF extension qualities are gated on IIIF_EXTENSIONS") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  // Disabled by default
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/0/negative.jpg"),
      std::invalid_argument);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/0/stretch.jpg"),
      std::invalid_argument);

  // Enabled: all extension qualities must produce an image
  ServerFixture f2;
  f2.make_image("test.tif", 512, 256, 3);
  IIIF::extensions = true;

  const char* qualities[] = {"negative", "stretch", "equalization", "log",
                             "pca", "dstretch"};
  for (const char* quality : qualities) {
    INFO("quality: " << quality);
    f2.reset_view();
    f2.reset_response();
    const std::string request =
        std::string("test.tif/full/full/0/") + quality + ".jpg";
    test_protocol::run_iiif(f2, request);
    std::string header;
    std::string body;
    REQUIRE(test_protocol::split_response(f2, header, body));
    CHECK(test_protocol::is_jpeg(body));
  }
}


TEST_CASE("IIIF output format selection") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  // Unsupported formats are rejected
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/0/default.gif"),
      std::invalid_argument);

  // TIFF is always available and lossless
  test_protocol::run_iiif(f, "test.tif/full/full/0/default.tif");
  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: image/tiff") != std::string::npos);
  TiffImage image;
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.width == 512);
  CHECK(image.height == 256);
  CHECK(image.channels == 3);

#ifdef HAVE_PNG
  ServerFixture png;
  png.make_image("test.tif", 512, 256, 3);
  test_protocol::run_iiif(png, "test.tif/full/full/0/default.png");
  REQUIRE(test_protocol::split_response(png, header, body));
  CHECK(header.find("Content-Type: image/png") != std::string::npos);
  // PNG signature followed by the IHDR chunk: byte 24 is the bit depth
  REQUIRE(body.size() > 25);
  CHECK(static_cast<unsigned char>(body[0]) == 0x89);
  CHECK(body.substr(1, 3) == "PNG");
  CHECK(static_cast<unsigned char>(body[24]) == 8);
#endif

#ifdef HAVE_WEBP
  ServerFixture webp;
  webp.make_image("test.tif", 512, 256, 3);
  test_protocol::run_iiif(webp, "test.tif/full/full/0/default.webp");
  REQUIRE(test_protocol::split_response(webp, header, body));
  CHECK(header.find("Content-Type: image/webp") != std::string::npos);
  REQUIRE(body.size() > 12);
  CHECK(body.substr(0, 4) == "RIFF");
  CHECK(body.substr(8, 4) == "WEBP");
#endif

#ifdef HAVE_AVIF
  ServerFixture avif;
  avif.make_image("test.tif", 512, 256, 3);
  test_protocol::run_iiif(avif, "test.tif/full/full/0/default.avif");
  REQUIRE(test_protocol::split_response(avif, header, body));
  CHECK(header.find("Content-Type: image/avif") != std::string::npos);
  REQUIRE(body.size() > 8);
  CHECK(body.substr(4, 4) == "ftyp");
#endif

#ifdef HAVE_JXL
  ServerFixture jxl;
  jxl.make_image("test.tif", 512, 256, 3);
  test_protocol::run_iiif(jxl, "test.tif/full/full/0/default.jxl");
  REQUIRE(test_protocol::split_response(jxl, header, body));
  CHECK(header.find("Content-Type: image/jxl") != std::string::npos);
  CHECK(body.size() > 100);
#endif
}


TEST_CASE("IIIF output bit depth suffixes") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  IIIF::extensions = true;

  std::string header;
  std::string body;
  TiffImage image;

  // 16 bit fixed point
  test_protocol::run_iiif(f, "test.tif/full/full/0/default.tif:16");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.bit_depth == 16);
  CHECK(image.sample_format == SAMPLEFORMAT_UINT);

  // 32 bit floating point
  f.reset_view();
  f.reset_response();
  test_protocol::run_iiif(f, "test.tif/full/full/0/default.tif:32F");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.bit_depth == 32);
  CHECK(image.sample_format == SAMPLEFORMAT_IEEEFP);

  // 16 bit floating point is converted to binary16 by the TIFF encoder
  f.reset_view();
  f.reset_response();
  test_protocol::run_iiif(f, "test.tif/full/full/0/default.tif:16F");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(test_protocol::decode_tiff(body, image));
  CHECK(image.bit_depth == 16);
  CHECK(image.sample_format == SAMPLEFORMAT_IEEEFP);

  // Depths unsupported by the output format are rejected
  f.reset_view();
  f.reset_response();
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/0/default.jpg:16"),
      std::invalid_argument);

#ifdef HAVE_PNG
  // 16 bit PNG
  f.reset_view();
  f.reset_response();
  test_protocol::run_iiif(f, "test.tif/full/full/0/default.png:16");
  REQUIRE(test_protocol::split_response(f, header, body));
  REQUIRE(body.size() > 25);
  CHECK(static_cast<unsigned char>(body[24]) == 16);

  // Unsupported depths are rejected
  f.reset_view();
  f.reset_response();
  CHECK_THROWS_AS(
      test_protocol::run_iiif(f, "test.tif/full/full/0/default.png:12"),
      std::invalid_argument);
#endif

  // Without extensions the depth suffix is not parsed at all, so the whole
  // format string is rejected
  ServerFixture plain;
  plain.make_image("test.tif", 512, 256, 3);
  CHECK_THROWS_AS(
      test_protocol::run_iiif(plain, "test.tif/full/full/0/default.png:16"),
      std::invalid_argument);
}


TEST_CASE("IIIF exact tile requests are passed directly to JTL (issue 289)") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);

  LogCapture log;
  f.session.loglevel = 3;

  // A region that coincides exactly with tile 0 at full resolution, using an
  // explicit w,h size (issue #289) as well as the width-only form.
  test_protocol::run_iiif(f, "test.tif/0,0,64,64/64,64/0/default.jpg");
  CHECK(log.str().find("JTL handler reached") != std::string::npos);
  CHECK(log.str().find("CVT handler reached") == std::string::npos);

  std::string header;
  std::string body;
  REQUIRE(test_protocol::split_response(f, header, body));
  CHECK(header.find("Content-Type: image/jpeg") != std::string::npos);
  CHECK(header.find("Content-Length:") != std::string::npos);

  JpegInfo info = test_protocol::jpeg_info(body);
  CHECK(info.width == 64);
  CHECK(info.height == 64);

  f.reset_view();
  f.reset_response();
  log.clear();
  test_protocol::run_iiif(f, "test.tif/0,0,64,64/64,/0/default.jpg");
  CHECK(log.str().find("JTL handler reached") != std::string::npos);
  CHECK(log.str().find("CVT handler reached") == std::string::npos);
  REQUIRE(test_protocol::split_response(f, header, body));
  info = test_protocol::jpeg_info(body);
  CHECK(info.width == 64);
  CHECK(info.height == 64);
}


TEST_CASE("IIIF requests are limited by the maximum output size") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  f.view.setMaxSize(100);

  const JpegInfo info = check_jpeg(f, "test.tif/full/full/0/default.jpg");

  CHECK(info.width == 100);
  CHECK(info.height == 50);
}


TEST_CASE("IIIF stack delimiter selects a page within an image") {
  ServerFixture f;
  f.make_image("test.tif", 512, 256, 3);
  IIIF::delimiter = ";";

  // The ";0" page index must be stripped from the identifier: the request
  // would otherwise fail as the file "test.tif;0" does not exist
  const JpegInfo info =
      check_jpeg(f, "test.tif;0/full/full/0/default.jpg");

  CHECK(info.width == 512);
  CHECK(info.height == 256);
  CHECK(f.view.xangle == 0);
}

