#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "Watermark.h"

#include <tiffio.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace {

std::string temporary_path() {
  const char* tmpdir = std::getenv("TMPDIR");
  std::string dir = (tmpdir != NULL && tmpdir[0] != '\0') ? tmpdir : "/tmp";
  while (dir.size() > 1 && dir[dir.size() - 1] == '/')
    dir.erase(dir.size() - 1);
  return dir + "/iipsrv-watermark-XXXXXX";
}

struct TempFile {
  std::string path;

  TempFile() {
    std::string tmpl = temporary_path();
    std::vector<char> buffer(tmpl.begin(), tmpl.end());
    buffer.push_back('\0');
    int fd = mkstemp(buffer.data());
    if (fd >= 0) close(fd);
    path = buffer.data();
  }

  ~TempFile() { std::remove(path.c_str()); }
};

bool write_watermark_tiff(const std::string& path, unsigned int width,
                          unsigned int height, unsigned int channels,
                          const std::vector<unsigned char>& data) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) return false;

  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, channels);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC,
               channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);
  TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);

  for (unsigned int y = 0; y < height; y++) {
    unsigned char* row = const_cast<unsigned char*>(
        data.data() + static_cast<std::size_t>(y) * width * channels);
    if (TIFFWriteScanline(tif, row, y, 0) < 0) {
      TIFFClose(tif);
      return false;
    }
  }

  TIFFClose(tif);
  return true;
}

void apply_watermark(const std::vector<unsigned char>& watermark_data,
                     unsigned int width, unsigned int height, float opacity,
                     void* data, unsigned int output_width,
                     unsigned int output_height, unsigned int channels,
                     unsigned int bpc, bool floating_point) {
  TempFile file;
  REQUIRE(write_watermark_tiff(file.path, width, height, 3, watermark_data));

  Watermark watermark(file.path, opacity, 1.0f);
  watermark.init();
  REQUIRE(watermark.isSet());
  watermark.apply(data, output_width, output_height, channels, bpc, 0,
                  floating_point);
}

std::vector<unsigned char> test_watermark_data() {
  return {
      10,  20,  30,
      40,  50,  60,
      70,  80,  90,
      100, 110, 120
  };
}

}  // namespace

TEST_CASE("8 bit watermark applied to 8 bit RGB output") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned char> output(12, 200);

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 3, 8, false);

  for (std::size_t i = 0; i < output.size(); i++) {
    const unsigned int expected =
        std::min<unsigned int>(200u + wm[i], 255u);
    CHECK(output[i] == expected);
  }
}

TEST_CASE("8 bit watermark applied to 16 bit RGB output") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned short> output(12, 1000);

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 3, 16, false);

  for (std::size_t i = 0; i < output.size(); i++) {
    const unsigned int expected =
        std::min<unsigned int>(1000u + wm[i] * 257u, 65535u);
    CHECK(output[i] == expected);
  }
}

TEST_CASE("8 bit watermark applied to 32 bit fixed point RGB output") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned int> output(12, 1000000000u);

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 3, 32, false);

  for (std::size_t i = 0; i < output.size(); i++) {
    const uint64_t expected = std::min<uint64_t>(
        1000000000ULL + static_cast<uint64_t>(wm[i]) * 16843009ULL,
        std::numeric_limits<unsigned int>::max());
    CHECK(output[i] == expected);
  }
}

TEST_CASE("8 bit watermark applied to normalized float RGB output") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<float> output(12, 0.1f);

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 3, 32, true);

  for (std::size_t i = 0; i < output.size(); i++) {
    const float expected = std::min(0.1f + wm[i] / 255.0f, 1.0f);
    CHECK(output[i] == doctest::Approx(expected).epsilon(1e-6));
  }
}

TEST_CASE("1 channel output uses watermark green") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned char> output(4, 10);

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 1, 8, false);

  for (std::size_t i = 0; i < output.size(); i++) {
    const unsigned int expected = std::min<unsigned int>(10u + wm[i * 3 + 1], 255u);
    CHECK(output[i] == expected);
  }
}

TEST_CASE("2 channel output leaves alpha unchanged") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned char> output(8, 10);
  for (std::size_t i = 1; i < output.size(); i += 2) output[i] = 42;

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 2, 8, false);

  for (std::size_t i = 0; i < 4; i++) {
    const unsigned int expected = std::min<unsigned int>(10u + wm[i * 3 + 1], 255u);
    CHECK(output[i * 2] == expected);
    CHECK(output[i * 2 + 1] == 42);
  }
}

TEST_CASE("4 channel output leaves alpha unchanged") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned char> output(16, 10);
  for (std::size_t i = 3; i < output.size(); i += 4) output[i] = 42;

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 4, 8, false);

  for (std::size_t i = 0; i < 4; i++) {
    for (unsigned int k = 0; k < 3; k++) {
      const unsigned int expected =
          std::min<unsigned int>(10u + wm[i * 3 + k], 255u);
      CHECK(output[i * 4 + k] == expected);
    }
    CHECK(output[i * 4 + 3] == 42);
  }
}

TEST_CASE("Watermark output is clipped to the sample maximum") {
  const std::vector<unsigned char> wm(12, 255);
  std::vector<unsigned short> output(12, 65000);

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 3, 16, false);

  for (std::size_t i = 0; i < output.size(); i++) {
    CHECK(output[i] == 65535);
  }
}

TEST_CASE("Watermark opacity is applied before scaling") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<unsigned char> output(12, 10);

  apply_watermark(wm, 2, 2, 0.5f, output.data(), 2, 2, 3, 8, false);

  for (std::size_t i = 0; i < output.size(); i++) {
    const unsigned int effective = static_cast<unsigned char>(wm[i] * 0.5f);
    const unsigned int expected = std::min<unsigned int>(10u + effective, 255u);
    CHECK(output[i] == expected);
  }
}

TEST_CASE("NaN float samples are sanitized before watermarking") {
  const std::vector<unsigned char> wm = test_watermark_data();
  std::vector<float> output(12, std::numeric_limits<float>::quiet_NaN());

  apply_watermark(wm, 2, 2, 1.0f, output.data(), 2, 2, 3, 32, true);

  for (std::size_t i = 0; i < output.size(); i++) {
    const float expected = std::min(wm[i] / 255.0f, 1.0f);
    CHECK(output[i] == doctest::Approx(expected).epsilon(1e-6));
  }
}
