// Tests for the parameter-only command handlers in Task.cc.
//
// These commands only update the View / Session state; they do not touch an
// image file or produce output.  The test links against the object files from
// the main build, so run ./configure && make in the repository root first.
//
// Build and run with the Makefile in this directory:
//   make test_parameters
//   ./test_parameters
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "Task.h"

// Main.cc defines this global.  It is referenced by the logging paths in the
// task handlers, so provide it here when Main.o is not linked.
Logger logfile;

namespace {

struct Fixture {
  View view;
  Session session;
  IIPImage image;
  IIPImage* image_ptr;

  Fixture() : session(), image_ptr(&image) {
    session.view = &view;
    session.loglevel = 0;
    session.logfile = nullptr;
    session.image = &image_ptr;

    view.setImageSize(1000, 500);
    view.setMaxResolutions(1);
    view.getResolution({1000}, {500});

    image.channels = 3;
    image.min.assign(3, 0.0f);
    image.max.assign(3, 1.0f);
  }
};

template <typename T>
void run(Fixture& fixture, const std::string& argument) {
  T task;
  task.run(&fixture.session, argument);
}

std::string matrix_with_values(std::size_t count) {
  std::string result = "[";
  for (std::size_t i = 0; i < count; ++i) {
    if (i != 0) result += ",";
    result += "1";
  }
  result += "]";
  return result;
}

}  // namespace


TEST_CASE("Task factory dispatches parameter commands") {
  const char* commands[] = {"CTW", "WID", "HEI", "CNT", "TFM", "GAM",
                            "RGN", "ROT", "SHD", "CMP", "INV", "COL",
                            "CNV", "LYR", "SDS", "MINMAX", "QLT"};
  for (const char* command : commands) {
    INFO("command: " << command);
    std::unique_ptr<Task> task(Task::factory(command));
    CHECK(task.get() != nullptr);
  }

  std::unique_ptr<Task> wid(Task::factory("wid"));
  REQUIRE(wid.get() != nullptr);
  CHECK(dynamic_cast<WID*>(wid.get()) != nullptr);

  std::unique_ptr<Task> ctw(Task::factory("Ctw"));
  REQUIRE(ctw.get() != nullptr);
  CHECK(dynamic_cast<CTW*>(ctw.get()) != nullptr);

  CHECK(Task::factory("not-a-command") == nullptr);
}


TEST_CASE("WID sets the requested width and keeps the aspect ratio") {
  Fixture fixture;
  WID task;

  task.run(&fixture.session, "250");
  std::vector<unsigned int> size = fixture.view.getRequestSize();
  REQUIRE(size.size() == 2);
  CHECK(size[0] == 250);
  CHECK(size[1] == 125);

  task.run(&fixture.session, "0");
  size = fixture.view.getRequestSize();
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);

  task.run(&fixture.session, "abc");
  size = fixture.view.getRequestSize();
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);

  task.run(&fixture.session, "250px");
  size = fixture.view.getRequestSize();
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);
}


TEST_CASE("WID rejects negative widths") {
  Fixture fixture;
  WID task;

  task.run(&fixture.session, "-1");

  // Negative values are invalid and rejected, so the size stays unchanged.
  const std::vector<unsigned int> size = fixture.view.getRequestSize();
  REQUIRE(size.size() == 2);
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);
}


TEST_CASE("HEI sets the requested height and keeps the aspect ratio") {
  Fixture fixture;
  HEI task;

  task.run(&fixture.session, "100");
  std::vector<unsigned int> size = fixture.view.getRequestSize();
  REQUIRE(size.size() == 2);
  CHECK(size[0] == 200);
  CHECK(size[1] == 100);

  task.run(&fixture.session, "0");
  size = fixture.view.getRequestSize();
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);

  task.run(&fixture.session, "xyz");
  size = fixture.view.getRequestSize();
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);

  task.run(&fixture.session, "100px");
  size = fixture.view.getRequestSize();
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);
}


TEST_CASE("HEI rejects negative heights") {
  Fixture fixture;
  HEI task;

  task.run(&fixture.session, "-5");

  const std::vector<unsigned int> size = fixture.view.getRequestSize();
  REQUIRE(size.size() == 2);
  CHECK(size[0] == 1000);
  CHECK(size[1] == 500);
}


TEST_CASE("CNT parses numeric contrast") {
  Fixture fixture;
  CNT task;

  task.run(&fixture.session, "2.5");
  CHECK(fixture.view.contrast == doctest::Approx(2.5));
  CHECK_FALSE(fixture.view.equalization);

  task.run(&fixture.session, "1.5");
  CHECK(fixture.view.contrast == doctest::Approx(1.5));

  fixture.view.contrast = 1.0;
  task.run(&fixture.session, "garbage");
  CHECK(fixture.view.contrast == doctest::Approx(1.0));
  CHECK_FALSE(fixture.view.equalization);
}


TEST_CASE("BPC parses integer output depths") {
  {
    Fixture fixture;
    BPC task;
    task.run(&fixture.session, "8");
    CHECK(fixture.view.bpc == 8);
    CHECK(fixture.view.sample_type == SampleType::FIXEDPOINT);
  }

  {
    Fixture fixture;
    BPC task;
    task.run(&fixture.session, "16");
    CHECK(fixture.view.bpc == 16);
    CHECK(fixture.view.sample_type == SampleType::FIXEDPOINT);
  }

  {
    Fixture fixture;
    BPC task;
    task.run(&fixture.session, "32");
    CHECK(fixture.view.bpc == 32);
    CHECK(fixture.view.sample_type == SampleType::FIXEDPOINT);
  }
}


TEST_CASE("BPC parses floating point output depths") {
  for (const char* argument : {"16F", "16f"}) {
    INFO("argument: " << argument);
    Fixture fixture;
    BPC task;
    task.run(&fixture.session, argument);
    // View::bpc holds the requested output depth; floating point output is
    // buffered as 32 bit floats upstream of the encoder.
    CHECK(fixture.view.bpc == 16);
    CHECK(fixture.view.sample_type == SampleType::FLOATINGPOINT);
  }

  for (const char* argument : {"32F", "32f"}) {
    INFO("argument: " << argument);
    Fixture fixture;
    BPC task;
    task.run(&fixture.session, argument);
    CHECK(fixture.view.bpc == 32);
    CHECK(fixture.view.sample_type == SampleType::FLOATINGPOINT);
  }
}


TEST_CASE("BPC rejects unsupported output depths") {
  for (const char* argument : {"", "8F", "8f", "10", "12", "64", "16FF", "abc"}) {
    INFO("argument: " << argument);
    Fixture fixture;
    BPC task;
    task.run(&fixture.session, argument);
    // Unsupported depths are rejected, leaving the defaults untouched.
    CHECK(fixture.view.bpc == 8);
    CHECK(fixture.view.sample_type == SampleType::FIXEDPOINT);
  }
}


TEST_CASE("CNT enables histogram equalization") {
  Fixture fixture;
  CNT task;

  task.run(&fixture.session, "EQ");
  CHECK(fixture.view.equalization);

  Fixture lower;
  task.run(&lower.session, "equalization");
  CHECK(lower.view.equalization);
}


TEST_CASE("CNT parses contrast stretching and clipping") {
  {
    Fixture fixture;
    CNT task;
    task.run(&fixture.session, "ST");
    CHECK(fixture.view.contrast == doctest::Approx(-1.0));
    CHECK(fixture.view.clip == doctest::Approx(100.0));
  }

  {
    Fixture fixture;
    CNT task;
    task.run(&fixture.session, "stretch:99");
    CHECK(fixture.view.contrast == doctest::Approx(-1.0));
    CHECK(fixture.view.clip == doctest::Approx(99.0));
  }

  {
    Fixture fixture;
    CNT task;
    task.run(&fixture.session, "stretch:150");
    CHECK(fixture.view.contrast == doctest::Approx(-1.0));
    CHECK(fixture.view.clip == doctest::Approx(100.0));
  }

  {
    Fixture fixture;
    CNT task;
    task.run(&fixture.session, "stretch:-5");
    CHECK(fixture.view.contrast == doctest::Approx(-1.0));
    CHECK(fixture.view.clip == doctest::Approx(100.0));
  }

  {
    Fixture fixture;
    CNT task;
    task.run(&fixture.session, "stretch:abc");
    CHECK(fixture.view.contrast == doctest::Approx(-1.0));
    CHECK(fixture.view.clip == doctest::Approx(100.0));
  }
}


TEST_CASE("GAM parses gamma and log transforms") {
  {
    Fixture fixture;
    GAM task;
    task.run(&fixture.session, "2.2");
    CHECK(fixture.view.gamma == doctest::Approx(2.2));
  }

  {
    Fixture fixture;
    GAM task;
    task.run(&fixture.session, "log");
    CHECK(fixture.view.gamma == doctest::Approx(-1.0));
  }

  {
    Fixture fixture;
    GAM task;
    task.run(&fixture.session, "Logarithm");
    CHECK(fixture.view.gamma == doctest::Approx(-1.0));
  }

  {
    Fixture fixture;
    GAM task;
    task.run(&fixture.session, "1.8x");
    // Trailing junk is rejected, so the default gamma is kept.
    CHECK(fixture.view.gamma == doctest::Approx(1.0));
  }

  {
    Fixture fixture;
    GAM task;
    task.run(&fixture.session, "abc");
    // Invalid input is rejected, so the default gamma is kept.
    CHECK(fixture.view.gamma == doctest::Approx(1.0));
  }
}


TEST_CASE("TFM selects PCA and decorrelation stretch") {
  {
    Fixture fixture;
    TFM task;
    task.run(&fixture.session, "pca");
    CHECK(fixture.view.pca);
    CHECK_FALSE(fixture.view.decorrelation);
  }

  {
    Fixture fixture;
    TFM task;
    task.run(&fixture.session, "PCA");
    CHECK(fixture.view.pca);
  }

  {
    Fixture fixture;
    TFM task;
    task.run(&fixture.session, "dstretch");
    CHECK(fixture.view.decorrelation);
    CHECK_FALSE(fixture.view.pca);
  }

  {
    Fixture fixture;
    TFM task;
    task.run(&fixture.session, "unknown");
    CHECK_FALSE(fixture.view.pca);
    CHECK_FALSE(fixture.view.decorrelation);
  }
}


TEST_CASE("CTW parses colour twist matrices") {
  {
    Fixture fixture;
    CTW task;
    task.run(&fixture.session, "[1,0,0;0,1,0;0,0,1]");
    REQUIRE(fixture.view.ctw.size() == 3);
    REQUIRE(fixture.view.ctw[0].size() == 3);
    CHECK(fixture.view.ctw[0][0] == doctest::Approx(1.0));
    CHECK(fixture.view.ctw[1][1] == doctest::Approx(1.0));
    CHECK(fixture.view.ctw[2][2] == doctest::Approx(1.0));
    CHECK(fixture.view.ctw[0][1] == doctest::Approx(0.0));
  }

  {
    Fixture fixture;
    CTW task;
    task.run(&fixture.session, "[0.5,0.5]");
    REQUIRE(fixture.view.ctw.size() == 1);
    REQUIRE(fixture.view.ctw[0].size() == 2);
    CHECK(fixture.view.ctw[0][0] == doctest::Approx(0.5));
    CHECK(fixture.view.ctw[0][1] == doctest::Approx(0.5));
  }

  {
    Fixture fixture;
    CTW task;
    task.run(&fixture.session, "[1, 0; 0, 1]");
    REQUIRE(fixture.view.ctw.size() == 2);
    CHECK(fixture.view.ctw[0][0] == doctest::Approx(1.0));
    CHECK(fixture.view.ctw[0][1] == doctest::Approx(0.0));
    CHECK(fixture.view.ctw[1][0] == doctest::Approx(0.0));
    CHECK(fixture.view.ctw[1][1] == doctest::Approx(1.0));
  }
}


TEST_CASE("CTW rejects empty and oversized matrices") {
  {
    Fixture fixture;
    CTW task;
    task.run(&fixture.session, "[]");
    CHECK(fixture.view.ctw.empty());
  }

  {
    Fixture fixture;
    CTW task;
    task.run(&fixture.session, matrix_with_values(256));
    REQUIRE(fixture.view.ctw.size() == 1);
    CHECK(fixture.view.ctw[0].size() == 256);
  }

  {
    Fixture fixture;
    CTW task;
    task.run(&fixture.session, matrix_with_values(257));
    CHECK(fixture.view.ctw.empty());
  }
}


TEST_CASE("RGN parses region coordinates") {
  Fixture fixture;
  RGN task;

  task.run(&fixture.session, "0.1,0.2,0.5,0.5");
  CHECK(fixture.view.getViewLeft() == 100);
  CHECK(fixture.view.getViewTop() == 100);
  CHECK(fixture.view.getViewWidth() == 500);
  CHECK(fixture.view.getViewHeight() == 250);
}


TEST_CASE("RGN ignores incomplete or non-positive regions") {
  {
    Fixture fixture;
    RGN task;
    task.run(&fixture.session, "0.1,0.2,0.5");
    CHECK(fixture.view.getViewLeft() == 0);
    CHECK(fixture.view.getViewTop() == 0);
    CHECK(fixture.view.getViewWidth() == 1000);
    CHECK(fixture.view.getViewHeight() == 500);
  }

  {
    Fixture fixture;
    RGN task;
    task.run(&fixture.session, "0.1,0.2,0,0.5");
    CHECK(fixture.view.getViewLeft() == 0);
    CHECK(fixture.view.getViewTop() == 0);
    CHECK(fixture.view.getViewWidth() == 1000);
    CHECK(fixture.view.getViewHeight() == 500);
  }

  {
    Fixture fixture;
    RGN task;
    task.run(&fixture.session, "0.1,0.2,0.5,-0.5");
    CHECK(fixture.view.getViewLeft() == 0);
    CHECK(fixture.view.getViewTop() == 0);
    CHECK(fixture.view.getViewWidth() == 1000);
    CHECK(fixture.view.getViewHeight() == 500);
  }
}


TEST_CASE("RGN rejects extra coordinates and clamps out-of-range values") {
  {
    Fixture fixture;
    RGN task;
    task.run(&fixture.session, "0.1,0.2,0.5,0.5,0.9");
    // Extra coordinates are invalid and rejected, so the viewport is unchanged.
    CHECK(fixture.view.getViewLeft() == 0);
    CHECK(fixture.view.getViewTop() == 0);
    CHECK(fixture.view.getViewWidth() == 1000);
    CHECK(fixture.view.getViewHeight() == 500);
  }

  {
    Fixture fixture;
    RGN task;
    task.run(&fixture.session, "2,2,2,2");
    // The viewport is clamped so that it fits inside the image.
    CHECK(fixture.view.getViewLeft() == 999);
    CHECK(fixture.view.getViewTop() == 499);
    CHECK(fixture.view.getViewWidth() == 1);
    CHECK(fixture.view.getViewHeight() == 1);
  }

  {
    Fixture fixture;
    RGN task;
    task.run(&fixture.session, "bad,0.2,0.5,0.5");
    // Invalid input is rejected, so the viewport is unchanged.
    CHECK(fixture.view.getViewLeft() == 0);
    CHECK(fixture.view.getViewTop() == 0);
    CHECK(fixture.view.getViewWidth() == 1000);
    CHECK(fixture.view.getViewHeight() == 500);
  }
}


TEST_CASE("ROT parses rotation and flip requests") {
  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "90");
    CHECK(fixture.view.getRotation() == doctest::Approx(90.0));
    CHECK(fixture.view.flip == 0);
  }

  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "!90");
    CHECK(fixture.view.getRotation() == doctest::Approx(90.0));
    CHECK(fixture.view.flip == 1);
  }

  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "!180");
    CHECK(fixture.view.getRotation() == doctest::Approx(0.0));
    CHECK(fixture.view.flip == 2);
  }

  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "180");
    CHECK(fixture.view.getRotation() == doctest::Approx(180.0));
    CHECK(fixture.view.flip == 0);
  }

  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "90.5");
    CHECK(fixture.view.getRotation() == doctest::Approx(90.5));
  }

  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "-90");
    // Negative rotations are normalised to the range 0-360.
    CHECK(fixture.view.getRotation() == doctest::Approx(270.0));
  }

  {
    Fixture fixture;
    ROT task;
    task.run(&fixture.session, "abc");
    CHECK(fixture.view.getRotation() == doctest::Approx(0.0));
  }
}


TEST_CASE("SHD parses shading angles") {
  {
    Fixture fixture;
    SHD task;
    task.run(&fixture.session, "45,30");
    CHECK(fixture.view.shaded);
    CHECK(fixture.view.shade[0] == 45);
    CHECK(fixture.view.shade[1] == 30);
  }

  {
    Fixture fixture;
    SHD task;
    task.run(&fixture.session, "45,30,60");
    // Extra values are invalid and rejected, so shading is not enabled.
    CHECK_FALSE(fixture.view.shaded);
    CHECK(fixture.view.shade[0] == 0);
    CHECK(fixture.view.shade[1] == 0);
  }

  {
    Fixture fixture;
    SHD task;
    task.run(&fixture.session, "45");
    CHECK_FALSE(fixture.view.shaded);
    CHECK(fixture.view.shade[0] == 0);
    CHECK(fixture.view.shade[1] == 0);
  }

  {
    Fixture fixture;
    SHD task;
    task.run(&fixture.session, "abc,30");
    // Invalid input is rejected, so shading is not enabled.
    CHECK_FALSE(fixture.view.shaded);
    CHECK(fixture.view.shade[0] == 0);
    CHECK(fixture.view.shade[1] == 0);
  }

  {
    Fixture fixture;
    SHD task;
    task.run(&fixture.session, "");
    CHECK_FALSE(fixture.view.shaded);
  }
}


TEST_CASE("CMP selects colormaps and rejects unknown names") {
  struct Case {
    const char* argument;
    cmap_type expected;
    bool accepted;
  };
  const Case cases[] = {
      {"hot", HOT, true},     {"COLD", COLD, true},
      {"jet", JET, true},     {"blue", BLUE, true},
      {"green", GREEN, true}, {"red", RED, true},
      {"unknown", HOT, false}};

  for (const Case& test : cases) {
    INFO("argument: " << test.argument);
    Fixture fixture;
    CMP task;
    task.run(&fixture.session, test.argument);
    CHECK(fixture.view.cmapped == test.accepted);
    if (test.accepted) CHECK(fixture.view.cmap == test.expected);
  }
}


TEST_CASE("INV enables inversion regardless of its argument") {
  {
    Fixture fixture;
    INV task;
    task.run(&fixture.session, "");
    CHECK(fixture.view.inverted);
  }

  {
    Fixture fixture;
    INV task;
    task.run(&fixture.session, "ignored");
    CHECK(fixture.view.inverted);
  }
}


TEST_CASE("COL selects greyscale and binary output") {
  {
    Fixture fixture;
    COL task;
    task.run(&fixture.session, "grey");
    CHECK(fixture.view.colorspace == ColorSpace::GREYSCALE);
  }

  {
    Fixture fixture;
    COL task;
    task.run(&fixture.session, "gray");
    CHECK(fixture.view.colorspace == ColorSpace::GREYSCALE);
  }

  {
    Fixture fixture;
    COL task;
    task.run(&fixture.session, "binary");
    CHECK(fixture.view.colorspace == ColorSpace::BINARY);
  }

  {
    Fixture fixture;
    COL task;
    task.run(&fixture.session, "BINARY");
    CHECK(fixture.view.colorspace == ColorSpace::BINARY);
  }

  {
    Fixture fixture;
    COL task;
    task.run(&fixture.session, "unknown");
    CHECK(fixture.view.colorspace == ColorSpace::NONE);
  }

  {
    Fixture fixture;
    COL task;
    task.run(&fixture.session, "");
    CHECK(fixture.view.colorspace == ColorSpace::NONE);
  }
}


TEST_CASE("CNV parses predefined kernels") {
  Fixture fixture;
  CNV task;

  task.run(&fixture.session, "[sobel]");
  REQUIRE(fixture.view.convolution.size() == 9);
  CHECK(fixture.view.convolution[0] == doctest::Approx(-1.0));
  CHECK(fixture.view.convolution[1] == doctest::Approx(0.0));
  CHECK(fixture.view.convolution[2] == doctest::Approx(1.0));
  CHECK(fixture.view.convolution[3] == doctest::Approx(-2.0));
  CHECK(fixture.view.convolution[4] == doctest::Approx(0.0));
  CHECK(fixture.view.convolution[5] == doctest::Approx(2.0));
  CHECK(fixture.view.convolution[6] == doctest::Approx(-1.0));
  CHECK(fixture.view.convolution[7] == doctest::Approx(0.0));
  CHECK(fixture.view.convolution[8] == doctest::Approx(1.0));
}


TEST_CASE("CNV accepts predefined names without brackets") {
  Fixture fixture;
  CNV task;

  task.run(&fixture.session, "gaussian");

  REQUIRE(fixture.view.convolution.size() == 9);
  CHECK(fixture.view.convolution[0] == doctest::Approx(1.0));
  CHECK(fixture.view.convolution[4] == doctest::Approx(4.0));
  CHECK(fixture.view.convolution[8] == doctest::Approx(1.0));
}


TEST_CASE("CNV parses numeric square kernels") {
  Fixture fixture;
  CNV task;

  task.run(&fixture.session, "[1,2,3,4,5,6,7,8,9]");

  REQUIRE(fixture.view.convolution.size() == 9);
  for (std::size_t i = 0; i < 9; ++i) {
    CHECK(fixture.view.convolution[i] ==
          doctest::Approx(static_cast<float>(i + 1)));
  }
}


TEST_CASE("CNV rejects non-square, even and oversized kernels") {
  {
    Fixture fixture;
    CNV task;
    task.run(&fixture.session, "[1,2,3]");
    CHECK(fixture.view.convolution.empty());
  }

  {
    Fixture fixture;
    CNV task;
    task.run(&fixture.session, "[1,2,3,4]");
    CHECK(fixture.view.convolution.empty());
  }

  {
    Fixture fixture;
    CNV task;
    task.run(&fixture.session,
             "[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,"
             "24,25,26]");
    CHECK(fixture.view.convolution.empty());
  }
}


TEST_CASE("LYR sets the requested quality layer") {
  Fixture fixture;
  LYR task;

  task.run(&fixture.session, "5");
  CHECK(fixture.view.getLayers() == 5);
}


TEST_CASE("LYR ignores an empty argument") {
  Fixture fixture;
  LYR task;

  task.run(&fixture.session, "");

  CHECK(fixture.view.getLayers() == 0);
}


TEST_CASE("SDS parses one or two sequence angles") {
  {
    Fixture fixture;
    SDS task;
    task.run(&fixture.session, "45,30");
    CHECK(fixture.view.xangle == 45);
    CHECK(fixture.view.yangle == 30);
  }

  {
    Fixture fixture;
    SDS task;
    task.run(&fixture.session, "45");
    CHECK(fixture.view.xangle == 45);
    CHECK(fixture.view.yangle == 0);
  }

  {
    Fixture fixture;
    SDS task;
    task.run(&fixture.session, "45,abc");
    // Invalid input is rejected, so the default angles are kept.
    CHECK(fixture.view.xangle == 0);
    CHECK(fixture.view.yangle == 90);
  }

  {
    Fixture fixture;
    SDS task;
    task.run(&fixture.session, "abc");
    // Invalid input is rejected, so the default angles are kept.
    CHECK(fixture.view.xangle == 0);
    CHECK(fixture.view.yangle == 90);
  }

  {
    Fixture fixture;
    SDS task;
    task.run(&fixture.session, "");
    // Empty input is rejected, so the default angles are kept.
    CHECK(fixture.view.xangle == 0);
    CHECK(fixture.view.yangle == 90);
  }
}


TEST_CASE("MINMAX sets all channels") {
  Fixture fixture;
  MINMAX task;

  task.run(&fixture.session, "-:0,255");

  CHECK(fixture.view.minmax);
  for (int channel = 0; channel < 3; ++channel) {
    CHECK(fixture.image.min[channel] == doctest::Approx(0.0));
    CHECK(fixture.image.max[channel] == doctest::Approx(255.0));
  }
}


TEST_CASE("MINMAX sets a single channel") {
  Fixture fixture;
  MINMAX task;

  task.run(&fixture.session, "1:10,20");

  CHECK(fixture.view.minmax);
  CHECK(fixture.image.min[0] == doctest::Approx(0.0));
  CHECK(fixture.image.max[0] == doctest::Approx(1.0));
  CHECK(fixture.image.min[1] == doctest::Approx(10.0));
  CHECK(fixture.image.max[1] == doctest::Approx(20.0));
  CHECK(fixture.image.min[2] == doctest::Approx(0.0));
  CHECK(fixture.image.max[2] == doctest::Approx(1.0));
}


TEST_CASE("MINMAX rejects out-of-range channels") {
  {
    Fixture fixture;
    MINMAX task;
    task.run(&fixture.session, "3:10,20");
    CHECK_FALSE(fixture.view.minmax);
    CHECK(fixture.image.min[0] == doctest::Approx(0.0));
    CHECK(fixture.image.max[0] == doctest::Approx(1.0));
  }

  {
    Fixture fixture;
    MINMAX task;
    task.run(&fixture.session, "-5:10,20");
    CHECK_FALSE(fixture.view.minmax);
    CHECK(fixture.image.min[0] == doctest::Approx(0.0));
    CHECK(fixture.image.max[0] == doctest::Approx(1.0));
  }
}


TEST_CASE("MINMAX handles missing or extra values") {
  {
    Fixture fixture;
    MINMAX task;
    task.run(&fixture.session, "1:10");
    CHECK(fixture.image.min[1] == doctest::Approx(10.0));
    CHECK(fixture.image.max[1] == doctest::Approx(10.0));
  }

  {
    Fixture fixture;
    MINMAX task;
    task.run(&fixture.session, "1:10,20,30");
    // Extra values are invalid and rejected, so min/max stay at their defaults.
    CHECK(fixture.image.min[1] == doctest::Approx(0.0));
    CHECK(fixture.image.max[1] == doctest::Approx(1.0));
  }

  {
    Fixture fixture;
    MINMAX task;
    task.run(&fixture.session, "abc:10,20");
    // A non-numeric channel is invalid and rejected, so min/max stay at their
    // defaults.
    CHECK(fixture.image.min[0] == doctest::Approx(0.0));
    CHECK(fixture.image.max[0] == doctest::Approx(1.0));
  }
}


TEST_CASE("QLT sets encoder quality") {
  JPEGCompressor jpeg(75);
  TIFFCompressor tiff(0, 75);
#ifdef HAVE_PNG
  PNGCompressor png(6);
#endif
#ifdef HAVE_WEBP
  WebPCompressor webp(75);
#endif
#ifdef HAVE_AVIF
  AVIFCompressor avif(75);
#endif
#ifdef HAVE_JXL
  JXLCompressor jxl(75);
#endif

  Fixture fixture;
  fixture.session.jpeg = &jpeg;
  fixture.session.tiff = &tiff;
#ifdef HAVE_PNG
  fixture.session.png = &png;
#endif
#ifdef HAVE_WEBP
  fixture.session.webp = &webp;
#endif
#ifdef HAVE_AVIF
  fixture.session.avif = &avif;
#endif
#ifdef HAVE_JXL
  fixture.session.jxl = &jxl;
#endif

  QLT task;
  task.run(&fixture.session, "80");

  CHECK(jpeg.getQuality() == 80);
  CHECK(tiff.getQuality() == 80);
#ifdef HAVE_PNG
  CHECK(png.getQuality() == 9);
#endif
#ifdef HAVE_WEBP
  CHECK(webp.getQuality() == 80);
#endif
#ifdef HAVE_AVIF
  CHECK(avif.getQuality() == 80);
#endif
#ifdef HAVE_JXL
  CHECK(jxl.getQuality() == 80);
#endif
}


TEST_CASE("QLT strips a compression prefix and clamps values") {
  JPEGCompressor jpeg(75);
  TIFFCompressor tiff(0, 75);
#ifdef HAVE_PNG
  PNGCompressor png(6);
#endif
#ifdef HAVE_WEBP
  WebPCompressor webp(75);
#endif
#ifdef HAVE_AVIF
  AVIFCompressor avif(75);
#endif
#ifdef HAVE_JXL
  JXLCompressor jxl(75);
#endif

  Fixture fixture;
  fixture.session.jpeg = &jpeg;
  fixture.session.tiff = &tiff;
#ifdef HAVE_PNG
  fixture.session.png = &png;
#endif
#ifdef HAVE_WEBP
  fixture.session.webp = &webp;
#endif
#ifdef HAVE_AVIF
  fixture.session.avif = &avif;
#endif
#ifdef HAVE_JXL
  fixture.session.jxl = &jxl;
#endif

  QLT task;

  task.run(&fixture.session, "lzw:9");
  CHECK(jpeg.getQuality() == 9);
  CHECK(tiff.getQuality() == 9);
#ifdef HAVE_PNG
  CHECK(png.getQuality() == 9);
#endif
#ifdef HAVE_WEBP
  CHECK(webp.getQuality() == 9);
#endif
#ifdef HAVE_AVIF
  CHECK(avif.getQuality() == 9);
#endif
#ifdef HAVE_JXL
  CHECK(jxl.getQuality() == 9);
#endif

  task.run(&fixture.session, "200");
  CHECK(jpeg.getQuality() == 100);
  CHECK(tiff.getQuality() == 100);
#ifdef HAVE_PNG
  CHECK(png.getQuality() == 9);
#endif
#ifdef HAVE_WEBP
  CHECK(webp.getQuality() == 100);
#endif
#ifdef HAVE_AVIF
  CHECK(avif.getQuality() == 100);
#endif
#ifdef HAVE_JXL
  CHECK(jxl.getQuality() == 100);
#endif

  task.run(&fixture.session, "-5");
  CHECK(jpeg.getQuality() == 0);
  CHECK(tiff.getQuality() == 0);
#ifdef HAVE_PNG
  CHECK(png.getQuality() == 0);
#endif
#ifdef HAVE_WEBP
  CHECK(webp.getQuality() == -1);
#endif
#ifdef HAVE_AVIF
  CHECK(avif.getQuality() == -1);
#endif
#ifdef HAVE_JXL
  CHECK(jxl.getQuality() == -1);
#endif
}


TEST_CASE("QLT ignores an empty argument") {
  JPEGCompressor jpeg(75);
  TIFFCompressor tiff(0, 75);

  Fixture fixture;
  fixture.session.jpeg = &jpeg;
  fixture.session.tiff = &tiff;

  QLT task;
  task.run(&fixture.session, "");

  CHECK(jpeg.getQuality() == 75);
  CHECK(tiff.getQuality() == 75);
}
