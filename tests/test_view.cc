// Unit tests for the View class.
//
// These tests exercise the resolution and requested-size calculations that
// decide which pyramid level is decoded and how large the output is.  They
// use synthetic resolution lists so that no image fixtures are needed.
//
// Build and run with the Makefile in this directory:
//   make test_view
//   ./test_view
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "View.h"

namespace {

struct Pyramid {
  std::vector<unsigned int> widths;
  std::vector<unsigned int> heights;
};

// Build a TIFF/JPEG-style (floor) or JPEG2000-style (ceil) pyramid.
Pyramid make_pyramid( unsigned int w, unsigned int h, unsigned int levels, bool round_up ){
  Pyramid p;
  p.widths.push_back( w );
  p.heights.push_back( h );
  for( unsigned int i=1; i<levels; i++ ){
    if( round_up ){
      w = (w + 1) / 2;
      h = (h + 1) / 2;
    }
    else{
      w = w / 2;
      h = h / 2;
    }
    p.widths.push_back( w );
    p.heights.push_back( h );
  }
  return p;
}

View make_view( unsigned int w, unsigned int h, const Pyramid& p ){
  View v;
  v.setImageSize( w, h );
  v.setMaxResolutions( p.widths.size() );
  return v;
}

void check_request_size( View v, unsigned int wid, unsigned int hei,
                         unsigned int expected_w, unsigned int expected_h,
                         bool maintain_aspect = true ){
  v.maintain_aspect = maintain_aspect;
  v.setRequestWidth( wid );
  v.setRequestHeight( hei );
  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == expected_w );
  CHECK( size[1] == expected_h );
}

void check_resolution( View v, const Pyramid& p,
                       unsigned int wid, unsigned int hei,
                       unsigned int expected_req_w, unsigned int expected_req_h,
                       unsigned int expected_res,
                       unsigned int expected_view_w, unsigned int expected_view_h,
                       double expected_scale, bool maintain_aspect = true ){
  v.maintain_aspect = maintain_aspect;
  v.setRequestWidth( wid );
  v.setRequestHeight( hei );

  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == expected_req_w );
  CHECK( size[1] == expected_req_h );

  unsigned int res = v.getResolution( p.widths, p.heights );
  CHECK( res == expected_res );
  CHECK( v.getViewWidth() == expected_view_w );
  CHECK( v.getViewHeight() == expected_view_h );
  CHECK( v.getScale() == doctest::Approx( expected_scale ) );
}

} // namespace


TEST_CASE("View defaults and simple setters"){
  View v;

  CHECK( v.getMaxSize() == 0 );
  CHECK( v.getMinSize() == 1 );
  CHECK( v.allowUpscaling() );
  CHECK( v.getRotation() == doctest::Approx( 0.0 ) );
  CHECK( v.getImageWidth() == 0 );
  CHECK( v.getImageHeight() == 0 );
  CHECK( v.getLayers() == 0 );
  CHECK( v.maxICC() == -1 );
  CHECK( v.maxEXIF() == -1 );
  CHECK_FALSE( v.floatProcessing() );
  CHECK_FALSE( v.requireHistogram() );
  CHECK_FALSE( v.requireEigenvectors() );
  CHECK_FALSE( v.viewPortSet() );
  CHECK( v.maintain_aspect );
  CHECK( v.output_format == ImageEncoding::JPEG );
  CHECK( v.colorspace == ColorSpace::NONE );

  v.setImageSize( 1234, 567 );
  CHECK( v.getImageWidth() == 1234 );
  CHECK( v.getImageHeight() == 567 );

  v.setMaxSize( 3000 );
  CHECK( v.getMaxSize() == 3000 );

  v.setAllowUpscaling( false );
  CHECK_FALSE( v.allowUpscaling() );

  v.setRotation( 90.0f );
  CHECK( v.getRotation() == doctest::Approx( 90.0 ) );

  v.setMaxICC( 1024 );
  CHECK( v.maxICC() == 1024 );
  v.setMaxEXIF( 2048 );
  CHECK( v.maxEXIF() == 2048 );
}


TEST_CASE("setRotation guards against non-finite angles"){
  View v;
  v.setRotation( 30.0f );

  v.setRotation( std::numeric_limits<float>::quiet_NaN() );
  CHECK( v.getRotation() == doctest::Approx( 30.0 ) );

  v.setRotation( std::numeric_limits<float>::infinity() );
  CHECK( v.getRotation() == doctest::Approx( 30.0 ) );

  v.setRotation( -std::numeric_limits<float>::infinity() );
  CHECK( v.getRotation() == doctest::Approx( 30.0 ) );

  // Finite angles still work after a rejected value
  v.setRotation( 450.0f );
  CHECK( v.getRotation() == doctest::Approx( 90.0 ) );
}


TEST_CASE("getRequestSize: full image and single dimensions"){
  View v;
  v.setImageSize( 1000, 700 );

  // No WID/HEI: the full image size
  check_request_size( v, 0, 0, 1000, 700 );

  // Only one dimension requested: derive the other from the image aspect ratio
  check_request_size( v, 300, 0, 300, 210 );
  check_request_size( v, 333, 0, 333, 233 );
  check_request_size( v, 500, 0, 500, 350 );
  check_request_size( v, 1000, 0, 1000, 700 );
  check_request_size( v, 2000, 0, 2000, 1400 );

  check_request_size( v, 0, 210, 300, 210 );
  check_request_size( v, 0, 233, 333, 233 );
  check_request_size( v, 0, 350, 500, 350 );
  check_request_size( v, 0, 700, 1000, 700 );
  check_request_size( v, 0, 1400, 2000, 1400 );

  // Rounding to the nearest pixel
  check_request_size( v, 1, 0, 1, 1 );
  check_request_size( v, 0, 1, 1, 1 );
}


TEST_CASE("getRequestSize: bounding box with maintain_aspect"){
  View v;
  v.setImageSize( 1000, 700 );

  // Both dimensions set: fit inside the box, preserving aspect ratio
  check_request_size( v, 300, 300, 300, 210 );
  check_request_size( v, 300, 100, 143, 100 );
  check_request_size( v, 100, 300, 100, 70 );
  check_request_size( v, 1000, 1000, 1000, 700 );
  check_request_size( v, 2000, 2000, 2000, 1400 );

  // With maintain_aspect disabled the requested dimensions are used verbatim
  check_request_size( v, 300, 100, 300, 100, false );
  check_request_size( v, 100, 300, 100, 300, false );
  check_request_size( v, 1000, 1000, 1000, 1000, false );
}


TEST_CASE("getRequestSize: regions"){
  View v;
  v.setImageSize( 1000, 700 );
  v.setViewLeft( 0.1 );
  v.setViewTop( 0.2 );
  v.setViewWidth( 0.5 );
  v.setViewHeight( 0.4 );

  // Region is 500 x 280 pixels at full resolution
  check_request_size( v, 0, 0, 500, 280 );
  check_request_size( v, 250, 0, 250, 140 );
  check_request_size( v, 0, 140, 250, 140 );
  check_request_size( v, 250, 250, 250, 140 );
  check_request_size( v, 250, 100, 179, 100 );
  check_request_size( v, 250, 100, 250, 100, false );

  // A small region is not expanded to the full image size
  View small;
  small.setImageSize( 1000, 700 );
  small.setViewLeft( 0.5 );
  small.setViewTop( 0.5 );
  small.setViewWidth( 0.1 );
  small.setViewHeight( 0.1 );
  check_request_size( small, 0, 0, 100, 70 );
}


TEST_CASE("getRequestSize: regions with a single dimension"){
  View v = make_view( 1000, 700, make_pyramid( 1000, 700, 3, false ) );
  v.setViewWidth( 0.5 );
  v.setViewHeight( 0.25 );

  // Region is 500 x 175 pixels: the other dimension is derived from the
  // region aspect ratio rather than the full image ratio
  check_request_size( v, 0, 200, 571, 200 );
  check_request_size( v, 200, 0, 200, 70 );

  // The region ratio is also used when a MAX_CVT cap derives the other axis
  v.setMaxSize( 300 );
  check_request_size( v, 1000, 0, 300, 105 );
}


TEST_CASE("getRequestSize: bounding boxes over regions"){
  View v = make_view( 1000, 700, make_pyramid( 1000, 700, 3, false ) );
  v.setViewWidth( 0.5 );
  v.setViewHeight( 0.25 );

  // 500 x 175 region fit into a 200 x 200 box: height is the limiting axis
  check_request_size( v, 200, 200, 200, 70 );

  // 250 x 350 region: width is the limiting axis
  View w = make_view( 1000, 700, make_pyramid( 1000, 700, 3, false ) );
  w.setViewWidth( 0.25 );
  w.setViewHeight( 0.5 );
  check_request_size( w, 200, 200, 143, 200 );

  // A box matching the region aspect ratio passes through unchanged
  View exact = make_view( 1000, 700, make_pyramid( 1000, 700, 3, false ) );
  exact.setViewWidth( 0.5 );
  exact.setViewHeight( 0.5 );
  check_request_size( exact, 500, 350, 500, 350 );
}


TEST_CASE("getRequestSize: MAX_CVT caps the output size"){
  View v;
  v.setImageSize( 8742, 11656 );
  v.setMaxSize( 3000 );

  // Full image: 8742 x 11656 has aspect ratio 0.75, so the height is limiting
  check_request_size( v, 0, 0, 2250, 3000 );
  check_request_size( v, 8000, 0, 2250, 3000 );
  check_request_size( v, 0, 8000, 2250, 3000 );
  check_request_size( v, 8000, 8000, 2250, 3000 );
  check_request_size( v, 3000, 3000, 2250, 3000 );

  // Requests already within the limit are untouched
  check_request_size( v, 1000, 1000, 750, 1000 );
  check_request_size( v, 4000, 1000, 750, 1000 );

  // Independent dimensions are capped individually
  check_request_size( v, 4000, 1000, 3000, 1000, false );
  check_request_size( v, 1000, 4000, 1000, 3000, false );
  check_request_size( v, 5000, 5000, 3000, 3000, false );

  // With only one dimension requested the other is still derived from the
  // aspect ratio, even when maintain_aspect is disabled
  check_request_size( v, 8000, 0, 2250, 3000, false );
  check_request_size( v, 0, 8000, 2250, 3000, false );

  // A disabled limit does not cap anything
  View unlimited;
  unlimited.setImageSize( 8742, 11656 );
  unlimited.setMaxSize( -1 );
  check_request_size( unlimited, 0, 0, 8742, 11656 );
  check_request_size( unlimited, 8000, 0, 8000, 10667 );

  // Regions are capped using the region aspect ratio
  View region;
  region.setImageSize( 8742, 11656 );
  region.setMaxSize( 3000 );
  region.setViewWidth( 5000.0 / 8742.0 );
  region.setViewHeight( 5000.0 / 11656.0 );
  check_request_size( region, 0, 0, 3000, 3000 );

  View wide;
  wide.setImageSize( 8742, 11656 );
  wide.setMaxSize( 3000 );
  wide.setViewWidth( 5000.0 / 8742.0 );
  wide.setViewHeight( 2500.0 / 11656.0 );
  check_request_size( wide, 0, 0, 3000, 1500 );

  View tall;
  tall.setImageSize( 8742, 11656 );
  tall.setMaxSize( 3000 );
  tall.setViewWidth( 2500.0 / 8742.0 );
  tall.setViewHeight( 5000.0 / 11656.0 );
  check_request_size( tall, 0, 0, 1500, 3000 );
}


TEST_CASE("getResolution: exact resolution levels"){
  Pyramid p = make_pyramid( 1000, 700, 3, false ); // 1000x700, 500x350, 250x175
  View v = make_view( 1000, 700, p );

  check_resolution( v, p, 0, 0, 1000, 700, 2, 1000, 700, 1.0 );
  check_resolution( v, p, 1000, 0, 1000, 700, 2, 1000, 700, 1.0 );
  check_resolution( v, p, 500, 0, 500, 350, 1, 500, 350, 1.0 );
  check_resolution( v, p, 250, 0, 250, 175, 0, 250, 175, 1.0 );
  check_resolution( v, p, 0, 350, 500, 350, 1, 500, 350, 1.0 );
  check_resolution( v, p, 0, 175, 250, 175, 0, 250, 175, 1.0 );

  // Between levels: pick the next larger level and scale down
  check_resolution( v, p, 300, 0, 300, 210, 1, 500, 350, 0.6 );
  check_resolution( v, p, 600, 0, 600, 420, 2, 1000, 700, 0.6 );
  check_resolution( v, p, 100, 0, 100, 70, 0, 250, 175, 0.4 );
  check_resolution( v, p, 0, 210, 300, 210, 1, 500, 350, 0.6 );
  check_resolution( v, p, 0, 100, 143, 100, 0, 250, 175, 100.0 / 175.0 );

  // Upscaling requests stay at the full resolution
  check_resolution( v, p, 2000, 0, 2000, 1400, 2, 1000, 700, 1.0 );
  check_resolution( v, p, 0, 1400, 2000, 1400, 2, 1000, 700, 1.0 );
}


TEST_CASE("getResolution: between and below available levels"){
  Pyramid p = make_pyramid( 1000, 1000, 4, false ); // 1000, 500, 250, 125
  View v = make_view( 1000, 1000, p );

  check_resolution( v, p, 400, 0, 400, 400, 2, 500, 500, 0.8 );
  check_resolution( v, p, 501, 0, 501, 501, 3, 1000, 1000, 0.501 );
  check_resolution( v, p, 250, 0, 250, 250, 1, 250, 250, 1.0 );
  check_resolution( v, p, 251, 0, 251, 251, 2, 500, 500, 0.502 );

  // Below the smallest resolution: use the smallest and upscale
  check_resolution( v, p, 125, 0, 125, 125, 0, 125, 125, 1.0 );
  check_resolution( v, p, 100, 0, 100, 100, 0, 125, 125, 0.8 );
  check_resolution( v, p, 10, 0, 10, 10, 0, 125, 125, 0.08 );

  // Beyond the full resolution: stay at full resolution
  check_resolution( v, p, 2000, 0, 2000, 2000, 3, 1000, 1000, 1.0 );
}


TEST_CASE("getResolution: levels rounded up or down"){
  // TIFF/JPEG-style floor rounding: 1001x701 -> 500x350 -> 250x175
  Pyramid floor_p = make_pyramid( 1001, 701, 3, false );
  View floor_v = make_view( 1001, 701, floor_p );

  check_resolution( floor_v, floor_p, 250, 0, 250, 175, 0, 250, 175, 1.0 );
  check_resolution( floor_v, floor_p, 251, 0, 251, 176, 1, 500, 350, 251.0 / 500.0 );

  // JPEG2000-style ceil rounding: 1001x701 -> 501x351 -> 251x176
  Pyramid ceil_p = make_pyramid( 1001, 701, 3, true );
  View ceil_v = make_view( 1001, 701, ceil_p );

  check_resolution( ceil_v, ceil_p, 251, 0, 251, 176, 0, 250, 175, 1.0 );
  check_resolution( ceil_v, ceil_p, 252, 0, 252, 176, 1, 501, 351, 252.0 / 501.0 );
  check_resolution( ceil_v, ceil_p, 501, 0, 501, 351, 1, 501, 351, 1.0 );
  check_resolution( ceil_v, ceil_p, 502, 0, 502, 352, 2, 1001, 701, 502.0 / 1001.0 );
}


TEST_CASE("getResolution: both dimensions must fit"){
  Pyramid p = make_pyramid( 1000, 1000, 3, false ); // 1000, 500, 250
  View v = make_view( 1000, 1000, p );

  check_resolution( v, p, 400, 400, 400, 400, 1, 500, 500, 0.8, false );
  check_resolution( v, p, 600, 400, 600, 400, 2, 1000, 1000, 0.4, false );
  check_resolution( v, p, 400, 600, 400, 600, 2, 1000, 1000, 0.4, false );
  check_resolution( v, p, 250, 250, 250, 250, 0, 250, 250, 1.0, false );
  check_resolution( v, p, 251, 250, 251, 250, 1, 500, 500, 0.5, false );
  check_resolution( v, p, 250, 251, 250, 251, 1, 500, 500, 0.5, false );
}


TEST_CASE("getResolution: width and height lists are checked independently"){
  // Non-uniform levels: the height is limiting for some requests even though
  // the width would fit at a lower resolution.
  Pyramid p;
  p.widths  = { 1000, 500, 250 };
  p.heights = { 1000, 600, 300 };
  View v = make_view( 1000, 1000, p );
  v.maintain_aspect = false;

  v.setRequestWidth( 400 );
  v.setRequestHeight( 500 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );

  v.setRequestWidth( 600 );
  v.setRequestHeight( 300 );
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );

  v.setRequestWidth( 400 );
  v.setRequestHeight( 700 );
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );

  v.setRequestWidth( 250 );
  v.setRequestHeight( 300 );
  CHECK( v.getResolution( p.widths, p.heights ) == 0 );

  v.setRequestWidth( 251 );
  v.setRequestHeight( 300 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
}


TEST_CASE("Regression: issue 273 - ^!800,800 must match explicit 800,257"){
  // Source image 4785x1539, five resolution levels
  Pyramid p = make_pyramid( 4785, 1539, 5, false );
  // 4785x1539, 2392x769, 1196x384, 598x192, 299x96

  // IIIF "full/^!800,800": confined to an 800x800 box, aspect ratio maintained
  View confined = make_view( 4785, 1539, p );
  confined.setRequestWidth( 800 );
  confined.setRequestHeight( 800 );
  confined.maintain_aspect = true;

  std::vector<unsigned int> confined_size = confined.getRequestSize();
  CHECK( confined_size[0] == 800 );
  CHECK( confined_size[1] == 257 );

  unsigned int confined_res = confined.getResolution( p.widths, p.heights );
  unsigned int confined_view_w = confined.getViewWidth();
  unsigned int confined_view_h = confined.getViewHeight();
  float confined_scale = confined.getScale();

  // IIIF "full/800,257": explicit size, aspect ratio not enforced
  View explicit_size = make_view( 4785, 1539, p );
  explicit_size.setRequestWidth( 800 );
  explicit_size.setRequestHeight( 257 );
  explicit_size.maintain_aspect = false;

  std::vector<unsigned int> explicit_request = explicit_size.getRequestSize();
  CHECK( explicit_request[0] == 800 );
  CHECK( explicit_request[1] == 257 );

  unsigned int explicit_res = explicit_size.getResolution( p.widths, p.heights );
  unsigned int explicit_view_w = explicit_size.getViewWidth();
  unsigned int explicit_view_h = explicit_size.getViewHeight();
  float explicit_scale = explicit_size.getScale();

  // Both forms must select the same resolution (the old bug picked a much
  // lower resolution for the confined request, forcing a large upscale)
  CHECK( confined_res == explicit_res );
  CHECK( confined_res == 2 );
  CHECK( confined_view_w == 1196 );
  CHECK( confined_view_h == 384 );
  CHECK( confined_view_w == explicit_view_w );
  CHECK( confined_view_h == explicit_view_h );
  CHECK( confined_scale == doctest::Approx( explicit_scale ) );
  CHECK( confined_scale == doctest::Approx( 800.0 / 1196.0 ) );
}


TEST_CASE("Regression: issue 274 - MAX_CVT with a full image request"){
  // Source image 8742x11656, six resolution levels, MAX_CVT=3000
  Pyramid p = make_pyramid( 8742, 11656, 6, false );
  // 8742x11656, 4371x5828, 2185x2914, 1092x1457, 546x728, 273x364

  View v = make_view( 8742, 11656, p );
  v.setMaxSize( 3000 );

  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == 2250 );
  CHECK( size[1] == 3000 );

  unsigned int res = v.getResolution( p.widths, p.heights );
  CHECK( res == 3 );

  // The selected source level must be the real 2185x2914 level, not a
  // mis-indexed level (the old code returned 546x728 here)
  CHECK( v.getViewWidth() == 2185 );
  CHECK( v.getViewHeight() == 2914 );
  CHECK( v.getViewWidth() <= 3000 );
  CHECK( v.getViewHeight() <= 3000 );
  CHECK( v.getScale() == doctest::Approx( 1.0 ) );
}


TEST_CASE("Regression: issue 274 - out-of-range region is clamped"){
  Pyramid p = make_pyramid( 8742, 11656, 6, false );
  View v = make_view( 8742, 11656, p );
  v.setMaxSize( 3000 );

  // RGN=10,10,10,10 uses pixel values instead of normalized values.  The
  // setters clamp them to the bottom-right corner of the image.
  v.setViewLeft( 10.0 );
  v.setViewTop( 10.0 );
  v.setViewWidth( 10.0 );
  v.setViewHeight( 10.0 );

  CHECK( v.viewPortSet() );

  // The output must still be capped to 2250x3000, not 1x3000
  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == 2250 );
  CHECK( size[1] == 3000 );

  unsigned int res = v.getResolution( p.widths, p.heights );
  CHECK( res == 3 );

  // The clamped region is a single pixel at the bottom-right corner.
  // The pixel getters are clamped in-bounds, so this is the last pixel
  // column/row (0-indexed), not the level width/height.
  CHECK( v.getViewLeft() == 2184 );
  CHECK( v.getViewTop() == 2913 );
  CHECK( v.getViewWidth() == 1 );
  CHECK( v.getViewHeight() == 1 );
}


TEST_CASE("Region without WID/HEI uses the region size, not the full image"){
  Pyramid p = make_pyramid( 8742, 11656, 6, false );
  View v = make_view( 8742, 11656, p );

  // A 10x10 pixel region at the top-left corner
  v.setViewLeft( 10.0 / 8742.0 );
  v.setViewTop( 10.0 / 11656.0 );
  v.setViewWidth( 10.0 / 8742.0 );
  v.setViewHeight( 10.0 / 11656.0 );

  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == 10 );
  CHECK( size[1] == 10 );

  // No explicit size: decode the region at full resolution
  unsigned int res = v.getResolution( p.widths, p.heights );
  CHECK( res == 5 );
  CHECK( v.getViewLeft() == 10 );
  CHECK( v.getViewTop() == 10 );
  CHECK( v.getViewWidth() == 10 );
  CHECK( v.getViewHeight() == 10 );
}


TEST_CASE("MAX_CVT: selected source level is consistent with the returned resolution"){
  // Power-of-two image so that the level sizes are exact
  Pyramid p = make_pyramid( 10000, 10000, 8, false );
  // 10000, 5000, 2500, 1250, 625, 312, 156, 78

  // The requested output is capped to 2000x2000.  The cap loop must move
  // from 5000 down to 2500 and then to 1250, and res_width/res_height must
  // be updated to the 1250 level (the old code left them at 312).
  {
    View v = make_view( 10000, 10000, p );
    v.setMaxSize( 2000 );
    std::vector<unsigned int> size = v.getRequestSize();
    CHECK( size[0] == 2000 );
    CHECK( size[1] == 2000 );
    CHECK( v.getResolution( p.widths, p.heights ) == 4 );
    CHECK( v.getViewWidth() == 1250 );
    CHECK( v.getViewHeight() == 1250 );
  }

  // A single cap step: 5000 -> 2500
  {
    View v = make_view( 10000, 10000, p );
    v.setMaxSize( 3000 );
    CHECK( v.getRequestSize()[0] == 3000 );
    CHECK( v.getResolution( p.widths, p.heights ) == 5 );
    CHECK( v.getViewWidth() == 2500 );
    CHECK( v.getViewHeight() == 2500 );
  }

  // A single cap step: 1250 -> 625
  {
    View v = make_view( 10000, 10000, p );
    v.setMaxSize( 1000 );
    CHECK( v.getRequestSize()[0] == 1000 );
    CHECK( v.getResolution( p.widths, p.heights ) == 3 );
    CHECK( v.getViewWidth() == 625 );
    CHECK( v.getViewHeight() == 625 );
  }

  // Down to the smallest available level
  {
    View v = make_view( 10000, 10000, p );
    v.setMaxSize( 100 );
    CHECK( v.getRequestSize()[0] == 100 );
    CHECK( v.getResolution( p.widths, p.heights ) == 0 );
    CHECK( v.getViewWidth() == 78 );
    CHECK( v.getViewHeight() == 78 );
  }

  // An explicit size below MAX_CVT must not reduce the source resolution
  {
    View v = make_view( 10000, 10000, p );
    v.setMaxSize( 2000 );
    v.setRequestWidth( 1000 );
    v.setRequestHeight( 1000 );
    CHECK( v.getResolution( p.widths, p.heights ) == 4 );
    CHECK( v.getViewWidth() == 1250 );
    CHECK( v.getViewHeight() == 1250 );
  }

  // An explicit size above MAX_CVT is capped, and the source level follows
  {
    View v = make_view( 10000, 10000, p );
    v.setMaxSize( 2000 );
    v.setRequestWidth( 8000 );
    v.setRequestHeight( 8000 );
    CHECK( v.getRequestSize()[0] == 2000 );
    CHECK( v.getResolution( p.widths, p.heights ) == 4 );
    CHECK( v.getViewWidth() == 1250 );
    CHECK( v.getViewHeight() == 1250 );
  }
}


TEST_CASE("Single-level pyramid"){
  Pyramid p = make_pyramid( 1000, 700, 1, false );

  // No request: the only level is also the full resolution
  View v = make_view( 1000, 700, p );
  check_request_size( v, 0, 0, 1000, 700 );
  CHECK( v.getResolution( p.widths, p.heights ) == 0 );
  CHECK( v.getViewWidth() == 1000 );
  CHECK( v.getViewHeight() == 700 );
  CHECK( v.getScale() == doctest::Approx( 1.0 ) );

  // Downscaling requests resample from the single level
  v.setRequestWidth( 500 );
  v.setRequestHeight( 350 );
  CHECK( v.getResolution( p.widths, p.heights ) == 0 );
  CHECK( v.getScale() == doctest::Approx( 0.5 ) );

  // Upscaling requests cannot leave the single level; the scale is clamped
  View up = make_view( 1000, 700, p );
  up.setRequestWidth( 2000 );
  up.setRequestHeight( 1400 );
  CHECK( up.getResolution( p.widths, p.heights ) == 0 );
  CHECK( up.getScale() == doctest::Approx( 1.0 ) );

  // MAX_CVT cannot step below the only available level
  View capped = make_view( 1000, 700, p );
  capped.setMaxSize( 300 );
  check_request_size( capped, 1000, 700, 300, 210 );
  CHECK( capped.getResolution( p.widths, p.heights ) == 0 );
  CHECK( capped.getScale() == doctest::Approx( 1.0 ) );
}


TEST_CASE("getScale"){
  Pyramid p = make_pyramid( 1000, 700, 3, false );
  View v = make_view( 1000, 700, p );

  // No request: no scaling
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );
  CHECK( v.getScale() == doctest::Approx( 1.0 ) );

  // Exact level sizes
  v.setRequestWidth( 500 );
  v.setRequestHeight( 0 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
  CHECK( v.getScale() == doctest::Approx( 1.0 ) );

  // Between levels
  v.setRequestWidth( 300 );
  v.setRequestHeight( 0 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
  CHECK( v.getScale() == doctest::Approx( 0.6 ) );

  v.setRequestWidth( 600 );
  v.setRequestHeight( 0 );
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );
  CHECK( v.getScale() == doctest::Approx( 0.6 ) );

  v.setRequestWidth( 100 );
  v.setRequestHeight( 0 );
  CHECK( v.getResolution( p.widths, p.heights ) == 0 );
  CHECK( v.getScale() == doctest::Approx( 0.4 ) );

  // Height-only request
  v.setRequestWidth( 0 );
  v.setRequestHeight( 210 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
  CHECK( v.getScale() == doctest::Approx( 0.6 ) );

  // Rounding of the derived dimension
  v.setRequestWidth( 333 );
  v.setRequestHeight( 0 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
  CHECK( v.getScale() == doctest::Approx( 233.0 / 350.0 ) );

  // Upscaling is clamped to 1.0
  v.setRequestWidth( 2000 );
  v.setRequestHeight( 0 );
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );
  CHECK( v.getScale() == doctest::Approx( 1.0 ) );

  // Region scaling uses the region size, not the full image size
  View region = make_view( 1000, 700, p );
  region.setViewLeft( 0.1 );
  region.setViewTop( 0.1 );
  region.setViewWidth( 0.5 );
  region.setViewHeight( 0.5 );
  region.setRequestWidth( 250 );
  region.setRequestHeight( 175 );
  CHECK( region.getResolution( p.widths, p.heights ) == 1 );
  // The 500x350 region is decoded at half resolution (250x175), so no scaling
  CHECK( region.getScale() == doctest::Approx( 1.0 ) );

  // getScale before getResolution has no resolution information
  View untouched;
  untouched.setImageSize( 1000, 700 );
  CHECK( untouched.getScale() == doctest::Approx( 1.0 ) );
}


TEST_CASE("getScale: region with an explicit request"){
  Pyramid p = make_pyramid( 1000, 700, 4, false );
  View v = make_view( 1000, 700, p );
  v.setViewWidth( 0.5 );
  v.setViewHeight( 0.5 );
  v.setRequestWidth( 200 );
  v.setRequestHeight( 0 );

  // 500 x 350 region with a 200 wide request derived to 140 high, decoded
  // at the 250 x 175 level: the scale is 200/250, not the full-image 200/1000
  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == 200 );
  CHECK( size[1] == 140 );
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );
  CHECK( v.getViewWidth() == 250 );
  CHECK( v.getViewHeight() == 175 );
  CHECK( v.getScale() == doctest::Approx( 0.8 ) );

  // The same request without a region decodes at the 250 x 175 level and
  // scales by the same amount
  View full = make_view( 1000, 700, p );
  full.setRequestWidth( 200 );
  full.setRequestHeight( 0 );
  CHECK( full.getResolution( p.widths, p.heights ) == 1 );
  CHECK( full.getScale() == doctest::Approx( 0.8 ) );
}


TEST_CASE("Viewport setters and pixel getters"){
  Pyramid p = make_pyramid( 1000, 700, 3, false );
  View v = make_view( 1000, 700, p );
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );

  // Setters clamp to the valid 0..1 range
  v.setViewLeft( -0.5 );
  CHECK( v.getViewLeft() == 0 );
  v.setViewLeft( 1.5 );
  // Clamped to the last in-bounds pixel column (0-indexed)
  CHECK( v.getViewLeft() == 999 );
  v.setViewLeft( 0.25 );
  CHECK( v.getViewLeft() == 250 );
  v.setViewLeft( 0.0 );

  v.setViewTop( -0.5 );
  CHECK( v.getViewTop() == 0 );
  v.setViewTop( 1.5 );
  // Clamped to the last in-bounds pixel row (0-indexed)
  CHECK( v.getViewTop() == 699 );
  v.setViewTop( 0.25 );
  CHECK( v.getViewTop() == 175 );
  v.setViewTop( 0.0 );

  v.setViewWidth( -0.5 );
  CHECK( v.getViewWidth() == 1 );
  v.setViewWidth( 1.5 );
  CHECK( v.getViewWidth() == 1000 );
  v.setViewWidth( 0.5 );
  CHECK( v.getViewWidth() == 500 );
  v.setViewWidth( 1.0 );

  v.setViewHeight( -0.5 );
  CHECK( v.getViewHeight() == 1 );
  v.setViewHeight( 1.5 );
  CHECK( v.getViewHeight() == 700 );
  v.setViewHeight( 0.5 );
  CHECK( v.getViewHeight() == 350 );
  v.setViewHeight( 1.0 );

  // viewPortSet
  View full;
  full.setImageSize( 1000, 700 );
  CHECK_FALSE( full.viewPortSet() );
  full.setViewLeft( 0.1 );
  CHECK( full.viewPortSet() );
  full.setViewLeft( 0.0 );
  CHECK_FALSE( full.viewPortSet() );
  full.setViewTop( 0.1 );
  CHECK( full.viewPortSet() );
  full.setViewTop( 0.0 );
  CHECK_FALSE( full.viewPortSet() );
  full.setViewWidth( 0.5 );
  CHECK( full.viewPortSet() );
  full.setViewWidth( 1.0 );
  CHECK_FALSE( full.viewPortSet() );
  full.setViewHeight( 0.5 );
  CHECK( full.viewPortSet() );
  full.setViewHeight( 1.0 );
  CHECK_FALSE( full.viewPortSet() );

  // getViewSize returns the region size on the full-resolution canvas
  View size;
  size.setImageSize( 1000, 700 );
  size.setViewWidth( 0.5 );
  size.setViewHeight( 0.4 );
  std::vector<float> view_size = size.getViewSize();
  CHECK( view_size[0] == doctest::Approx( 500.0 ) );
  CHECK( view_size[1] == doctest::Approx( 280.0 ) );
}


TEST_CASE("Viewport setters: non-finite values"){
  Pyramid p = make_pyramid( 1000, 700, 3, false );
  View v = make_view( 1000, 700, p );
  v.getResolution( p.widths, p.heights );

  // NaN and infinities are all treated as unset: left/top fall back to 0
  v.setViewLeft( std::numeric_limits<double>::quiet_NaN() );
  CHECK( v.getViewLeft() == 0 );
  v.setViewLeft( std::numeric_limits<double>::infinity() );
  CHECK( v.getViewLeft() == 0 );
  v.setViewLeft( -std::numeric_limits<double>::infinity() );
  CHECK( v.getViewLeft() == 0 );

  v.setViewTop( std::numeric_limits<double>::quiet_NaN() );
  CHECK( v.getViewTop() == 0 );
  v.setViewTop( std::numeric_limits<double>::infinity() );
  CHECK( v.getViewTop() == 0 );
  v.setViewTop( -std::numeric_limits<double>::infinity() );
  CHECK( v.getViewTop() == 0 );

  // Width/height fall back to the minimum viewport size (1px)
  v.setViewWidth( std::numeric_limits<double>::quiet_NaN() );
  CHECK( v.getViewWidth() == 1 );
  CHECK( v.viewPortSet() );
  v.setViewWidth( -std::numeric_limits<double>::infinity() );
  CHECK( v.getViewWidth() == 1 );
  v.setViewHeight( std::numeric_limits<double>::quiet_NaN() );
  CHECK( v.getViewHeight() == 1 );
  v.setViewHeight( -std::numeric_limits<double>::infinity() );
  CHECK( v.getViewHeight() == 1 );

  // Positive infinity is clamped to the full size
  v.setViewWidth( std::numeric_limits<double>::infinity() );
  CHECK( v.getViewWidth() == 1000 );
  v.setViewHeight( std::numeric_limits<double>::infinity() );
  CHECK( v.getViewHeight() == 700 );
}


TEST_CASE("Viewport pixel getters at different resolutions"){
  Pyramid p = make_pyramid( 1000, 700, 3, false );

  View v = make_view( 1000, 700, p );
  v.setViewLeft( 0.1 );
  v.setViewTop( 0.2 );
  v.setViewWidth( 0.5 );
  v.setViewHeight( 0.4 );

  // Full resolution
  CHECK( v.getResolution( p.widths, p.heights ) == 2 );
  CHECK( v.getViewLeft() == 100 );
  CHECK( v.getViewTop() == 140 );
  CHECK( v.getViewWidth() == 500 );
  CHECK( v.getViewHeight() == 280 );

  // Half resolution
  v.setRequestWidth( 250 );
  v.setRequestHeight( 175 );
  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
  CHECK( v.getViewLeft() == 50 );
  CHECK( v.getViewTop() == 70 );
  CHECK( v.getViewWidth() == 250 );
  CHECK( v.getViewHeight() == 140 );

  // Quarter resolution
  v.setRequestWidth( 125 );
  v.setRequestHeight( 88 );
  CHECK( v.getResolution( p.widths, p.heights ) == 0 );
  CHECK( v.getViewLeft() == 25 );
  CHECK( v.getViewTop() == 35 );
  CHECK( v.getViewWidth() == 125 );
  CHECK( v.getViewHeight() == 70 );

  // Region extending beyond the right/bottom edge is cropped
  View cropped = make_view( 1000, 700, p );
  cropped.setViewLeft( 0.9 );
  cropped.setViewTop( 0.9 );
  cropped.setViewWidth( 0.5 );
  cropped.setViewHeight( 0.5 );
  CHECK( cropped.getResolution( p.widths, p.heights ) == 2 );
  CHECK( cropped.getViewLeft() == 900 );
  CHECK( cropped.getViewTop() == 630 );
  CHECK( cropped.getViewWidth() == 100 );
  CHECK( cropped.getViewHeight() == 70 );

  // Minimum viewport size is 1 pixel
  View tiny = make_view( 1000, 700, p );
  tiny.setViewWidth( 0.001 );
  tiny.setViewHeight( 0.001 );
  CHECK( tiny.getResolution( p.widths, p.heights ) == 2 );
  CHECK( tiny.getViewWidth() == 1 );
  CHECK( tiny.getViewHeight() == 1 );
}


TEST_CASE("Regression: issue 148 - tile view size rounding"){
  // Image 6000x5550 with the six levels reported in the issue.  The upper
  // tile of a 256px tile request must be 256x256; integer division of the
  // level size used to round it down to 256x255, which made IIIF send the
  // request to CVT instead of JTL.
  Pyramid p;
  p.widths  = { 6000, 3000, 1500, 750, 375, 187 };
  p.heights = { 5550, 2775, 1387, 693, 346, 173 };

  View v = make_view( 6000, 5550, p );
  v.setViewLeft( 0.0 );
  v.setViewTop( 0.0 );
  v.setViewWidth( 4096.0 / 6000.0 );
  v.setViewHeight( 4096.0 / 5550.0 );
  v.setRequestWidth( 256 );
  v.setRequestHeight( 0 );

  std::vector<unsigned int> size = v.getRequestSize();
  CHECK( size[0] == 256 );
  CHECK( size[1] == 256 );

  CHECK( v.getResolution( p.widths, p.heights ) == 1 );
  CHECK( v.getViewLeft() == 0 );
  CHECK( v.getViewTop() == 0 );
  CHECK( v.getViewWidth() == 256 );
  CHECK( v.getViewHeight() == 256 );
}


TEST_CASE("Quality layers"){
  View v;

  CHECK( v.getLayers() == 0 );

  v.setMaxLayers( 5 );
  CHECK( v.getLayers() == 5 );
  v.setLayers( 3 );
  CHECK( v.getLayers() == 3 );
  v.setLayers( 7 );
  CHECK( v.getLayers() == 5 );

  v.setMaxLayers( -1 );
  v.setLayers( 0 );
  CHECK( v.getLayers() == -1 );
  v.setLayers( 4 );
  CHECK( v.getLayers() == 4 );

  v.setMaxLayers( 0 );
  v.setLayers( 0 );
  CHECK( v.getLayers() == 0 );
  v.setLayers( 4 );
  CHECK( v.getLayers() == 4 );
}


TEST_CASE("Processing flags and metadata limits"){
  View v;

  CHECK_FALSE( v.floatProcessing() );
  v.contrast = 1.5f;
  CHECK( v.floatProcessing() );
  v.contrast = 1.0f;
  CHECK_FALSE( v.floatProcessing() );

  v.gamma = 2.0f;
  CHECK( v.floatProcessing() );
  v.gamma = 1.0f;

  v.cmapped = true;
  CHECK( v.floatProcessing() );
  v.cmapped = false;

  v.shaded = true;
  CHECK( v.floatProcessing() );
  v.shaded = false;

  v.inverted = true;
  CHECK( v.floatProcessing() );
  v.inverted = false;

  v.minmax = true;
  CHECK( v.floatProcessing() );
  v.minmax = false;

  v.decorrelation = true;
  CHECK( v.floatProcessing() );
  CHECK( v.requireEigenvectors() );
  v.decorrelation = false;
  CHECK_FALSE( v.requireEigenvectors() );

  v.pca = true;
  CHECK( v.floatProcessing() );
  CHECK( v.requireEigenvectors() );
  v.pca = false;

  v.ctw.push_back( std::vector<float>( 3, 0.0f ) );
  CHECK( v.floatProcessing() );
  v.ctw.clear();

  v.convolution.push_back( 1.0f );
  CHECK( v.floatProcessing() );
  v.convolution.clear();

  CHECK_FALSE( v.requireHistogram() );
  v.equalization = true;
  CHECK( v.requireHistogram() );
  v.equalization = false;

  v.colorspace = ColorSpace::BINARY;
  CHECK( v.requireHistogram() );
  v.colorspace = ColorSpace::NONE;

  v.contrast = -1.0f;
  CHECK( v.requireHistogram() );
  v.contrast = 1.0f;

  // maxICC is disabled by processing that changes the colour space
  CHECK( v.maxICC() == -1 );
  v.setMaxICC( 1024 );
  CHECK( v.maxICC() == 1024 );

  v.cmapped = true;
  CHECK( v.maxICC() == 0 );
  v.cmapped = false;

  v.shaded = true;
  CHECK( v.maxICC() == 0 );
  v.shaded = false;

  v.ctw.push_back( std::vector<float>( 3, 0.0f ) );
  CHECK( v.maxICC() == 0 );
  v.ctw.clear();

  v.pca = true;
  CHECK( v.maxICC() == 0 );
  v.pca = false;

  v.decorrelation = true;
  CHECK( v.maxICC() == 0 );
  v.decorrelation = false;

  v.colorspace = ColorSpace::GREYSCALE;
  CHECK( v.maxICC() == 0 );
  v.colorspace = ColorSpace::NONE;
  CHECK( v.maxICC() == 1024 );
}
