// Unit tests for flip and right-angle rotation transforms.
//
// Build and run with the Makefile in this directory:
//   make test_geometry
//   ./test_geometry

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "Transforms.h"
#include "RawTile.h"

#include <cstddef>
#include <vector>

namespace {

template<typename T>
bool equal(const RawTile& tile, const std::vector<T>& expected) {
  if (tile.dataLength != expected.size() * sizeof(T)) return false;
  const T* data = (const T*) tile.data;
  for (std::size_t i = 0; i < expected.size(); i++) {
    if (data[i] != expected[i]) return false;
  }
  return true;
}

template<typename T>
std::vector<T> horizontal_flip(const std::vector<T>& input, int w, int h,
                               int c) {
  std::vector<T> expected(input.size());
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      for (int k = 0; k < c; k++) {
        expected[((std::size_t) y * w + (w - 1 - x)) * c + k] =
            input[((std::size_t) y * w + x) * c + k];
      }
    }
  }
  return expected;
}

template<typename T>
std::vector<T> vertical_flip(const std::vector<T>& input, int w, int h,
                             int c) {
  std::vector<T> expected(input.size());
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      for (int k = 0; k < c; k++) {
        expected[((std::size_t) (h - 1 - y) * w + x) * c + k] =
            input[((std::size_t) y * w + x) * c + k];
      }
    }
  }
  return expected;
}

template<typename T>
std::vector<T> rotate_180(const std::vector<T>& input, int w, int h, int c) {
  std::vector<T> expected(input.size());
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      for (int k = 0; k < c; k++) {
        expected[((std::size_t) (h - 1 - y) * w + (w - 1 - x)) * c + k] =
            input[((std::size_t) y * w + x) * c + k];
      }
    }
  }
  return expected;
}

template<typename T>
std::vector<T> rotate_90(const std::vector<T>& input, int w, int h, int c) {
  std::vector<T> expected(input.size());
  for (int ny = 0; ny < w; ny++) {
    for (int nx = 0; nx < h; nx++) {
      for (int k = 0; k < c; k++) {
        expected[((std::size_t) ny * h + nx) * c + k] =
            input[((std::size_t) (h - 1 - nx) * w + ny) * c + k];
      }
    }
  }
  return expected;
}

template<typename T>
std::vector<T> rotate_270(const std::vector<T>& input, int w, int h, int c) {
  std::vector<T> expected(input.size());
  for (int ny = 0; ny < w; ny++) {
    for (int nx = 0; nx < h; nx++) {
      for (int k = 0; k < c; k++) {
        expected[((std::size_t) ny * h + nx) * c + k] =
            input[((std::size_t) nx * w + (w - 1 - ny)) * c + k];
      }
    }
  }
  return expected;
}

template<typename T>
void check_result(const RawTile& tile, const std::vector<T>& expected,
                  int expected_width, int expected_height) {
  CHECK(tile.width == (unsigned int) expected_width);
  CHECK(tile.height == (unsigned int) expected_height);
  CHECK(equal(tile, expected));
}

template<typename T>
void test_type(int bpc, SampleType sample_type) {
  const int width = 5;
  const int height = 3;
  const int channels = 3;

  RawTile source(0, 0, 0, 0, width, height, channels, bpc);
  source.sampleType = sample_type;
  source.allocate();
  source.dataLength = source.capacity;

  T* data = (T*) source.data;
  for (std::size_t i = 0; i < (std::size_t) width * height * channels; i++) {
    data[i] = (T) (i + 1);
  }
  const std::vector<T> input(data,
                             data + (std::size_t) width * height * channels);

  Transform transform;

  {
    RawTile tile(source);
    transform.flip(tile, 1);
    check_result(tile, horizontal_flip(input, width, height, channels),
                 width, height);
  }

  {
    RawTile tile(source);
    transform.flip(tile, 2);
    check_result(tile, vertical_flip(input, width, height, channels),
                 width, height);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, 90);
    check_result(tile, rotate_90(input, width, height, channels),
                 height, width);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, 180);
    check_result(tile, rotate_180(input, width, height, channels),
                 width, height);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, 270);
    check_result(tile, rotate_270(input, width, height, channels),
                 height, width);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, -90);
    check_result(tile, rotate_270(input, width, height, channels),
                 height, width);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, -180);
    check_result(tile, rotate_180(input, width, height, channels),
                 width, height);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, -270);
    check_result(tile, rotate_90(input, width, height, channels),
                 height, width);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, -450);
    check_result(tile, rotate_270(input, width, height, channels),
                 height, width);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, 450);
    check_result(tile, rotate_90(input, width, height, channels),
                 height, width);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, 45);
    check_result(tile, input, width, height);
  }

  {
    RawTile tile(source);
    transform.rotate(tile, 360);
    check_result(tile, input, width, height);
  }
}

}  // namespace

TEST_CASE("flip and rotate work for 8-bit data") {
  test_type<unsigned char>(8, SampleType::FIXEDPOINT);
}

TEST_CASE("flip and rotate work for 16-bit data") {
  test_type<unsigned short>(16, SampleType::FIXEDPOINT);
}

TEST_CASE("flip and rotate work for 32-bit fixed point data") {
  test_type<unsigned int>(32, SampleType::FIXEDPOINT);
}

TEST_CASE("flip and rotate work for 32-bit floating point data") {
  test_type<float>(32, SampleType::FLOATINGPOINT);
}
