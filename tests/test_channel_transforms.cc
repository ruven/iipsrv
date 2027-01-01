#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "Transforms.h"
#include "RawTile.h"

#include <cstddef>
#include <limits>
#include <vector>

namespace {

template<typename T>
RawTile make_tile(int width, int height, int channels, int bpc) {
  RawTile tile(0, 0, 0, 0, width, height, channels, bpc);
  tile.allocate();
  tile.dataLength = tile.capacity;
  return tile;
}

template<typename T>
void fill_sequence(RawTile& tile) {
  T* data = (T*) tile.data;
  const std::size_t count =
      (std::size_t) tile.width * tile.height * tile.channels;
  for (std::size_t i = 0; i < count; i++) data[i] = (T) (i + 1);
}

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
void test_flatten(int bpc) {
  const int width = 5;
  const int height = 3;
  const int channels = 4;
  RawTile tile = make_tile<T>(width, height, channels, bpc);
  fill_sequence<T>(tile);
  const std::size_t old_capacity = tile.capacity;
  const std::vector<T> input((T*) tile.data,
                             (T*) tile.data + width * height * channels);

  Transform transform;

  {
    RawTile flattened(tile);
    transform.flatten(flattened, 3);
    std::vector<T> expected;
    expected.reserve(width * height * 3);
    for (int i = 0; i < width * height; i++) {
      for (int k = 0; k < 3; k++) expected.push_back(input[i * channels + k]);
    }
    CHECK(flattened.channels == 3);
    CHECK(flattened.capacity == old_capacity);
    CHECK(equal(flattened, expected));
  }

  {
    RawTile flattened(tile);
    transform.flatten(flattened, 1);
    std::vector<T> expected;
    expected.reserve(width * height);
    for (int i = 0; i < width * height; i++) {
      expected.push_back(input[i * channels]);
    }
    CHECK(flattened.channels == 1);
    CHECK(flattened.capacity == old_capacity);
    CHECK(equal(flattened, expected));
  }
}

template<typename T>
T luminance(T r, T g, T b) {
  return (T) ((1254097ULL * (uint64_t) r + 2462056ULL * (uint64_t) g +
               478151ULL * (uint64_t) b + (1ULL << 21)) >> 22);
}

template<typename T>
void test_greyscale(int bpc) {
  const int width = 5;
  const int height = 3;
  const int channels = 3;
  RawTile tile = make_tile<T>(width, height, channels, bpc);
  fill_sequence<T>(tile);
  const std::vector<T> input((T*) tile.data,
                             (T*) tile.data + width * height * channels);

  Transform transform;
  transform.greyscale(tile);

  std::vector<T> expected;
  expected.reserve(width * height);
  for (int i = 0; i < width * height; i++) {
    expected.push_back(luminance(input[i * channels], input[i * channels + 1],
                                 input[i * channels + 2]));
  }

  CHECK(tile.channels == 1);
  CHECK(tile.capacity == (uint64_t) width * height * sizeof(T));
  CHECK(tile.dataLength == tile.capacity);
  CHECK(equal(tile, expected));
}

template<typename T>
void test_binary(int bpc) {
  const int width = 5;
  const int height = 3;
  const float threshold = 128.0f / 255.0f;
  const uint64_t maxval = (uint64_t) std::numeric_limits<T>::max();
  const T scaled_threshold = (T)((double)threshold * (double)maxval);

  Transform transform;

  {
    RawTile tile = make_tile<T>(width, height, 1, bpc);
    fill_sequence<T>(tile);
    const std::vector<T> input((T*) tile.data,
                               (T*) tile.data + width * height);
    transform.binary(tile, threshold);

    std::vector<T> expected(input.size());
    for (std::size_t i = 0; i < input.size(); i++) {
      expected[i] = input[i] < scaled_threshold ? (T) 0 : (T) maxval;
    }
    CHECK(tile.channels == 1);
    CHECK(equal(tile, expected));
  }

  {
    RawTile tile = make_tile<T>(width, height, 3, bpc);
    fill_sequence<T>(tile);
    const std::vector<T> input((T*) tile.data,
                               (T*) tile.data + width * height * 3);
    transform.binary(tile, threshold);

    std::vector<T> expected;
    expected.reserve(width * height);
    for (int i = 0; i < width * height; i++) {
      T grey = luminance(input[i * 3], input[i * 3 + 1], input[i * 3 + 2]);
      expected.push_back(grey < scaled_threshold ? (T) 0 : (T) maxval);
    }
    CHECK(tile.channels == 1);
    CHECK(equal(tile, expected));
  }

  {
    RawTile tile = make_tile<T>(width, height, 4, bpc);
    fill_sequence<T>(tile);
    const std::vector<T> input((T*) tile.data,
                               (T*) tile.data + width * height * 4);
    transform.binary(tile, threshold);
    CHECK(tile.channels == 4);
    CHECK(equal(tile, input));
  }
}

}  // namespace

TEST_CASE("flatten works for 8, 16 and 32 bit data") {
  test_flatten<unsigned char>(8);
  test_flatten<unsigned short>(16);
  test_flatten<unsigned int>(32);
}

TEST_CASE("greyscale works for 8, 16 and 32 bit data") {
  test_greyscale<unsigned char>(8);
  test_greyscale<unsigned short>(16);
  test_greyscale<unsigned int>(32);
}

TEST_CASE("binary works for 8, 16 and 32 bit data") {
  test_binary<unsigned char>(8);
  test_binary<unsigned short>(16);
  test_binary<unsigned int>(32);
}
