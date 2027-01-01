// Smoke tests for the public Transform API.
//
// Build and run with the Makefile in this directory:
//   make test_transforms
//   ./test_transforms
//   make check
//
// The tests check the shape and state of the output RawTile for every public
// transform, plus exact results for the simpler pixel operations.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include "RawTile.h"
#include "Transforms.h"

using doctest::Approx;

namespace {

RawTile make_tile(unsigned int width, unsigned int height, int channels,
                  int bpc, SampleType sample_type = SampleType::FIXEDPOINT) {
  RawTile tile(0, 0, 0, 0, static_cast<int>(width),
               static_cast<int>(height), channels, bpc);
  tile.sampleType = sample_type;
  tile.allocate();
  tile.dataLength = tile.capacity;
  return tile;
}

template <typename T>
T* samples(RawTile& tile) {
  return static_cast<T*>(tile.data);
}

template <typename T>
const T* samples(const RawTile& tile) {
  return static_cast<const T*>(tile.data);
}

template <typename T>
void fill(RawTile& tile, const std::vector<T>& values) {
  REQUIRE(values.size() <= static_cast<std::size_t>(tile.dataLength) /
                               sizeof(T));
  std::copy(values.begin(), values.end(), samples<T>(tile));
}

void fill_u8(RawTile& tile, const std::vector<unsigned int>& values) {
  std::vector<unsigned char> converted(values.begin(), values.end());
  fill(tile, converted);
}

void fill_u16(RawTile& tile, const std::vector<unsigned int>& values) {
  std::vector<unsigned short> converted(values.begin(), values.end());
  fill(tile, converted);
}

void fill_float(RawTile& tile, const std::vector<float>& values) {
  fill(tile, values);
}

template <typename T>
std::vector<T> read(const RawTile& tile, std::size_t count) {
  const T* data = samples<T>(tile);
  return std::vector<T>(data, data + count);
}

bool all_in_unit_range(const RawTile& tile) {
  const float* data = samples<float>(tile);
  const std::size_t count = tile.dataLength / sizeof(float);
  for (std::size_t i = 0; i < count; ++i) {
    if (!(data[i] >= 0.0f && data[i] <= 1.0f)) return false;
  }
  return true;
}

Histogram make_histogram(unsigned int bits = 12) {
  Histogram histogram;
  histogram.bits = bits;
  histogram.counts.assign(static_cast<std::size_t>(1) << bits, 0);
  return histogram;
}

}  // namespace


TEST_CASE("Transform reports its processing engine") {
  Transform transform;
  CHECK(transform.getDescription() == "CPU processor");
}


TEST_CASE("normalize converts fixed point samples to unit floats") {
  Transform transform;

  SUBCASE("8-bit multiband") {
    RawTile tile = make_tile(2, 1, 2, 8);
    fill_u8(tile, {0, 128, 255, 64});
    const std::vector<float> max = {255.0f, 255.0f};
    const std::vector<float> min = {0.0f, 0.0f};

    transform.normalize(tile, max, min);

    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
    CHECK(tile.memoryManaged == true);
    CHECK(tile.channels == 2);
    CHECK(tile.dataLength == 4 * sizeof(float));
    CHECK(tile.capacity == tile.dataLength);

    const std::vector<float> values = read<float>(tile, 4);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(128.0 / 255.0));
    CHECK(values[2] == Approx(1.0));
    CHECK(values[3] == Approx(64.0 / 255.0));
  }

  SUBCASE("16-bit") {
    RawTile tile = make_tile(2, 1, 1, 16);
    fill_u16(tile, {0, 65535});
    const std::vector<float> max = {65535.0f};
    const std::vector<float> min = {0.0f};

    transform.normalize(tile, max, min);

    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
    const std::vector<float> values = read<float>(tile, 2);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(1.0));
  }

  SUBCASE("custom min and max") {
    RawTile tile = make_tile(2, 1, 1, 8);
    fill_u8(tile, {10, 20});
    const std::vector<float> max = {20.0f};
    const std::vector<float> min = {10.0f};

    transform.normalize(tile, max, min);

    const std::vector<float> values = read<float>(tile, 2);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(1.0));
  }

  SUBCASE("already normalized float data is left alone") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.25f, 0.75f});
    const std::vector<float> max = {1.0f};
    const std::vector<float> min = {0.0f};

    transform.normalize(tile, max, min);

    const std::vector<float> values = read<float>(tile, 2);
    CHECK(values[0] == Approx(0.25));
    CHECK(values[1] == Approx(0.75));
  }
}


TEST_CASE("cmap expands the first band into three colour bands") {
  Transform transform;
  const cmap_type maps[] = {HOT, COLD, JET, BLUE, GREEN, RED};

  for (cmap_type map : maps) {
    RawTile tile = make_tile(4, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 0.25f, 0.5f, 1.0f});

    transform.cmap(tile, map);

    CHECK(tile.channels == 3);
    CHECK(tile.dataLength == 4 * 3 * sizeof(float));
    CHECK(tile.capacity == tile.dataLength);
    CHECK(all_in_unit_range(tile));
  }
}


TEST_CASE("cmap RED, GREEN and BLUE use only the first input band") {
  Transform transform;

  SUBCASE("RED") {
    RawTile tile = make_tile(2, 1, 2, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.25f, 0.9f, 0.75f, 0.1f});
    transform.cmap(tile, RED);
    const std::vector<float> values = read<float>(tile, 6);
    CHECK(values[0] == Approx(0.25));
    CHECK(values[1] == Approx(0.0));
    CHECK(values[2] == Approx(0.0));
    CHECK(values[3] == Approx(0.75));
    CHECK(values[4] == Approx(0.0));
    CHECK(values[5] == Approx(0.0));
  }

  SUBCASE("GREEN") {
    RawTile tile = make_tile(2, 1, 2, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.25f, 0.9f, 0.75f, 0.1f});
    transform.cmap(tile, GREEN);
    const std::vector<float> values = read<float>(tile, 6);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.25));
    CHECK(values[2] == Approx(0.0));
    CHECK(values[3] == Approx(0.0));
    CHECK(values[4] == Approx(0.75));
    CHECK(values[5] == Approx(0.0));
  }

  SUBCASE("BLUE") {
    RawTile tile = make_tile(2, 1, 2, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.25f, 0.9f, 0.75f, 0.1f});
    transform.cmap(tile, BLUE);
    const std::vector<float> values = read<float>(tile, 6);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.0));
    CHECK(values[2] == Approx(0.25));
    CHECK(values[3] == Approx(0.0));
    CHECK(values[4] == Approx(0.0));
    CHECK(values[5] == Approx(0.75));
  }
}


TEST_CASE("cmap HOT and JET endpoints are correct") {
  Transform transform;

  SUBCASE("HOT") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 1.0f});
    transform.cmap(tile, HOT);
    const std::vector<float> values = read<float>(tile, 6);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.0));
    CHECK(values[2] == Approx(0.0));
    CHECK(values[3] == Approx(1.0));
    CHECK(values[4] == Approx(1.0));
    CHECK(values[5] == Approx(1.0));
  }

  SUBCASE("JET") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 1.0f});
    transform.cmap(tile, JET);
    const std::vector<float> values = read<float>(tile, 6);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.0));
    CHECK(values[2] == Approx(0.5));
    CHECK(values[3] == Approx(0.5));
    CHECK(values[4] == Approx(0.0));
    CHECK(values[5] == Approx(0.0));
  }
}


TEST_CASE("inv inverts normalized floating point data") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {0.0f, 0.25f, 0.75f, 1.0f});

  transform.inv(tile);

  const std::vector<float> values = read<float>(tile, 4);
  CHECK(values[0] == Approx(1.0));
  CHECK(values[1] == Approx(0.75));
  CHECK(values[2] == Approx(0.25));
  CHECK(values[3] == Approx(0.0));
  CHECK(tile.channels == 1);
  CHECK(tile.dataLength == 4 * sizeof(float));
}


TEST_CASE("shade converts a normal map to a single luminance band") {
  Transform transform;
  RawTile tile = make_tile(2, 1, 3, 32, SampleType::FLOATINGPOINT);
  // First pixel has no surface data, second points straight up.
  fill_float(tile, {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f});

  transform.shade(tile, 0, 0);

  CHECK(tile.channels == 1);
  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
  CHECK(tile.dataLength == 2 * sizeof(float));
  CHECK(tile.capacity == tile.dataLength);
  const std::vector<float> values = read<float>(tile, 2);
  CHECK(values[0] == Approx(0.0));
  CHECK(values[1] == Approx(1.0));
}


TEST_CASE("LAB2sRGB converts floating point CIELAB") {
  Transform transform;
  RawTile tile = make_tile(2, 1, 3, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {100.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f});

  transform.LAB2sRGB(tile);

  const std::vector<float> values = read<float>(tile, 6);
  CHECK(values[0] == Approx(1.0).epsilon(1e-4));
  CHECK(values[1] == Approx(1.0).epsilon(1e-4));
  CHECK(values[2] == Approx(1.0).epsilon(1e-4));
  CHECK(values[3] == Approx(0.0).epsilon(1e-4));
  CHECK(values[4] == Approx(0.0).epsilon(1e-4));
  CHECK(values[5] == Approx(0.0).epsilon(1e-4));
}


TEST_CASE("LAB2sRGB converts 8-bit CIELAB and switches to float") {
  Transform transform;
  RawTile tile = make_tile(1, 1, 3, 8);
  fill_u8(tile, {255, 0, 0});

  transform.LAB2sRGB(tile);

  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
  CHECK(tile.channels == 3);
  CHECK(tile.dataLength == 3 * sizeof(float));
  const std::vector<float> values = read<float>(tile, 3);
  CHECK(values[0] == Approx(1.0).epsilon(1e-4));
  CHECK(values[1] == Approx(1.0).epsilon(1e-4));
  CHECK(values[2] == Approx(1.0).epsilon(1e-4));
}


TEST_CASE("sRGB2LAB and LAB2sRGB round trip") {
  Transform transform;
  RawTile tile = make_tile(3, 1, 3, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {0.2f, 0.4f, 0.6f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f});
  const std::vector<float> original = read<float>(tile, 9);

  transform.sRGB2LAB(tile);

  const std::vector<float> lab = read<float>(tile, 9);
  CHECK(lab[3] == Approx(100.0).epsilon(1e-3));
  CHECK(lab[4] == Approx(0.0).epsilon(1e-3));
  CHECK(lab[5] == Approx(0.0).epsilon(1e-3));
  CHECK(lab[6] == Approx(0.0).epsilon(1e-3));
  CHECK(lab[7] == Approx(0.0).epsilon(1e-3));
  CHECK(lab[8] == Approx(0.0).epsilon(1e-3));

  transform.LAB2sRGB(tile);

  const std::vector<float> round_trip = read<float>(tile, 9);
  for (std::size_t i = 0; i < original.size(); ++i) {
    CHECK(round_trip[i] == Approx(original[i]).epsilon(1e-3));
  }
}


TEST_CASE("scale_to_bpc leaves 8-bit data alone when targeting 8 bits") {
  Transform transform;
  RawTile tile = make_tile(2, 1, 1, 8);
  fill_u8(tile, {1, 2});
  transform.scale_to_bpc(tile, 8);
  CHECK(tile.bpc == 8);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(read<unsigned char>(tile, 2) == std::vector<unsigned char>{1, 2});
}


TEST_CASE("scale_to_bpc scales 8-bit data up to 16 bits") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 1, 8);
  fill_u8(tile, {0, 1, 127, 255});

  transform.scale_to_bpc(tile, 16);

  CHECK(tile.bpc == 16);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(tile.dataLength == 8);
  CHECK(tile.capacity == 8);
  const std::vector<unsigned short> values = read<unsigned short>(tile, 4);
  CHECK(values[0] == 0);
  CHECK(values[1] == 257);
  CHECK(values[2] == 32639);
  CHECK(values[3] == 65535);
}


TEST_CASE("scale_to_bpc scales 16-bit data down to 8 bits") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 1, 16);
  fill_u16(tile, {0, 255, 0x1234, 65535});

  transform.scale_to_bpc(tile, 8);

  CHECK(tile.bpc == 8);
  CHECK(tile.dataLength == 4);
  const std::vector<unsigned char> values = read<unsigned char>(tile, 4);
  CHECK(values[0] == 0);
  CHECK(values[1] == 0);
  CHECK(values[2] == 0x12);
  CHECK(values[3] == 255);
}


TEST_CASE("scale_to_bpc handles 32-bit fixed point data") {
  Transform transform;

  SUBCASE("32 to 16") {
    RawTile tile = make_tile(3, 1, 1, 32);
    fill(tile, std::vector<unsigned int>{0, 0x00010000u, 0xFFFFFFFFu});
    transform.scale_to_bpc(tile, 16);
    CHECK(tile.bpc == 16);
    CHECK(read<unsigned short>(tile, 3) ==
          std::vector<unsigned short>{0, 1, 65535});
  }

  SUBCASE("32 to 8") {
    RawTile tile = make_tile(3, 1, 1, 32);
    fill(tile, std::vector<unsigned int>{0, 0x01000000u, 0xFFFFFFFFu});
    transform.scale_to_bpc(tile, 8);
    CHECK(tile.bpc == 8);
    CHECK(read<unsigned char>(tile, 3) ==
          std::vector<unsigned char>{0, 1, 255});
  }
}


TEST_CASE("scale_to_bpc leaves matching data alone") {
  Transform transform;

  SUBCASE("already 16-bit") {
    RawTile tile = make_tile(2, 1, 1, 16);
    fill_u16(tile, {1, 65535});
    transform.scale_to_bpc(tile, 16);
    CHECK(tile.bpc == 16);
    CHECK(read<unsigned short>(tile, 2) ==
          std::vector<unsigned short>{1, 65535});
  }

  SUBCASE("already 32-bit float") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.1f, 0.9f});
    transform.scale_to_bpc(tile, 32, SampleType::FLOATINGPOINT);
    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
    const std::vector<float> values = read<float>(tile, 2);
    CHECK(values[0] == Approx(0.1));
    CHECK(values[1] == Approx(0.9));
  }
}


TEST_CASE("scale_to_bpc scales 8-bit data up to 32 bits") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 1, 8);
  fill_u8(tile, {0, 1, 127, 255});

  transform.scale_to_bpc(tile, 32);

  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(tile.dataLength == 16);
  CHECK(tile.capacity == 16);
  CHECK(read<unsigned int>(tile, 4) ==
        std::vector<unsigned int>{0, 16843009u, 2139062143u, 4294967295u});
}


TEST_CASE("scale_to_bpc scales 16-bit data up to 32 bits") {
  Transform transform;
  RawTile tile = make_tile(3, 1, 1, 16);
  fill_u16(tile, {0, 1, 65535});

  transform.scale_to_bpc(tile, 32);

  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(read<unsigned int>(tile, 3) ==
        std::vector<unsigned int>{0, 65537u, 4294967295u});
}


TEST_CASE("scale_to_bpc converts fixed point data to 32-bit float") {
  Transform transform;

  SUBCASE("8 to 32 float") {
    RawTile tile = make_tile(3, 1, 1, 8);
    fill_u8(tile, {0, 128, 255});
    transform.scale_to_bpc(tile, 32, SampleType::FLOATINGPOINT);
    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
    CHECK(tile.dataLength == 12);
    CHECK(tile.capacity == 12);
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(128.0 / 255.0));
    CHECK(values[2] == Approx(1.0));
  }

  SUBCASE("16 to 32 float") {
    RawTile tile = make_tile(3, 1, 1, 16);
    fill_u16(tile, {0, 32768, 65535});
    transform.scale_to_bpc(tile, 32, SampleType::FLOATINGPOINT);
    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(32768.0 / 65535.0));
    CHECK(values[2] == Approx(1.0));
  }

  SUBCASE("32 fixed to 32 float") {
    RawTile tile = make_tile(3, 1, 1, 32);
    fill(tile, std::vector<unsigned int>{0, 0x80000000u, 0xFFFFFFFFu});
    transform.scale_to_bpc(tile, 32, SampleType::FLOATINGPOINT);
    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.5).epsilon(1e-6));
    CHECK(values[2] == Approx(1.0));
  }
}


TEST_CASE("scale_to_bpc converts normalized floating point data to fixed point") {
  Transform transform;

  SUBCASE("to 8") {
    RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});
    transform.scale_to_bpc(tile, 8);
    CHECK(tile.bpc == 8);
    CHECK(tile.sampleType == SampleType::FIXEDPOINT);
    CHECK(read<unsigned char>(tile, 5) ==
          std::vector<unsigned char>{0, 0, 128, 255, 255});
  }

  SUBCASE("to 16") {
    RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});
    transform.scale_to_bpc(tile, 16);
    CHECK(tile.bpc == 16);
    CHECK(tile.sampleType == SampleType::FIXEDPOINT);
    CHECK(read<unsigned short>(tile, 5) ==
          std::vector<unsigned short>{0, 0, 32768, 65535, 65535});
  }

  SUBCASE("to 32") {
    RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});
    transform.scale_to_bpc(tile, 32);
    CHECK(tile.bpc == 32);
    CHECK(tile.sampleType == SampleType::FIXEDPOINT);
    CHECK(read<unsigned int>(tile, 5) ==
          std::vector<unsigned int>{0, 0, 2147483648u, 4294967295u, 4294967295u});
  }
}


TEST_CASE("contrast_and_quantize scales and clips floating point data to 16 bits") {
  Transform transform;
  RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});

  transform.contrast_and_quantize(tile, 1.0f, 16);

  CHECK(tile.bpc == 16);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(tile.dataLength == 10);
  CHECK(tile.capacity == 10);
  const std::vector<unsigned short> values = read<unsigned short>(tile, 5);
  CHECK(values[0] == 0);
  CHECK(values[1] == 0);
  CHECK(values[2] == 32768);
  CHECK(values[3] == 65535);
  CHECK(values[4] == 65535);
}


TEST_CASE("contrast_and_quantize scales and clips floating point data to 32 bits") {
  Transform transform;
  RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});

  transform.contrast_and_quantize(tile, 1.0f, 32);

  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(tile.dataLength == 20);
  CHECK(tile.capacity == 20);
  const std::vector<unsigned int> values = read<unsigned int>(tile, 5);
  CHECK(values[0] == 0);
  CHECK(values[1] == 0);
  CHECK(values[2] == 2147483648u);
  CHECK(values[3] == 4294967295u);
  CHECK(values[4] == 4294967295u);
}


TEST_CASE("contrast_and_quantize preserves 32-bit float output") {
  Transform transform;
  RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});

  transform.contrast_and_quantize(tile, 2.0f, 32, SampleType::FLOATINGPOINT);

  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
  CHECK(tile.channels == 1);
  CHECK(tile.dataLength == 5 * sizeof(float));
  CHECK(read<float>(tile, 5) ==
        std::vector<float>{0.0f, 0.0f, 1.0f, 1.0f, 1.0f});
}


TEST_CASE("contrast_and_quantize scales and clips floating point data to 8 bits") {
  Transform transform;
  RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {-0.5f, 0.0f, 0.5f, 1.0f, 1.5f});

  transform.contrast_and_quantize(tile, 1.0f, 8);

  CHECK(tile.bpc == 8);
  CHECK(tile.sampleType == SampleType::FIXEDPOINT);
  CHECK(tile.dataLength == 5);
  CHECK(tile.capacity == 5);
  const std::vector<unsigned char> values = read<unsigned char>(tile, 5);
  CHECK(values[0] == 0);
  CHECK(values[1] == 0);
  CHECK(values[2] == 128);
  CHECK(values[3] == 255);
  CHECK(values[4] == 255);
}


TEST_CASE("gamma applies the exponential transform") {
  Transform transform;

  SUBCASE("gamma 2") {
    RawTile tile = make_tile(4, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 0.25f, 0.5f, 1.0f});
    transform.gamma(tile, 2.0f);
    const std::vector<float> values = read<float>(tile, 4);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.0625));
    CHECK(values[2] == Approx(0.25));
    CHECK(values[3] == Approx(1.0));
  }

  SUBCASE("gamma 1 is a no-op") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.25f, 0.75f});
    transform.gamma(tile, 1.0f);
    const std::vector<float> values = read<float>(tile, 2);
    CHECK(values[0] == Approx(0.25));
    CHECK(values[1] == Approx(0.75));
  }

  SUBCASE("negative samples are clamped to zero") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {-1.0f, 0.5f});
    transform.gamma(tile, 2.0f);
    const std::vector<float> values = read<float>(tile, 2);
    CHECK(values[0] == Approx(0.0));
    CHECK(values[1] == Approx(0.25));
  }
}


TEST_CASE("log applies the logarithmic transform") {
  Transform transform;
  RawTile tile = make_tile(3, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {0.0f, 0.5f, 1.0f});

  transform.log(tile);

  const std::vector<float> values = read<float>(tile, 3);
  CHECK(values[0] == Approx(0.0));
  CHECK(values[1] == Approx(std::log(128.5) / std::log(256.0)));
  CHECK(values[2] == Approx(1.0));
}


TEST_CASE("rotate handles 90, 180 and 270 degrees") {
  Transform transform;

  SUBCASE("90 degrees") {
    RawTile tile = make_tile(2, 3, 1, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5});
    transform.rotate(tile, 90.0f);
    CHECK(tile.width == 3);
    CHECK(tile.height == 2);
    CHECK(read<unsigned char>(tile, 6) ==
          std::vector<unsigned char>{4, 2, 0, 5, 3, 1});
  }

  SUBCASE("180 degrees") {
    RawTile tile = make_tile(2, 3, 1, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5});
    transform.rotate(tile, 180.0f);
    CHECK(tile.width == 2);
    CHECK(tile.height == 3);
    CHECK(read<unsigned char>(tile, 6) ==
          std::vector<unsigned char>{5, 4, 3, 2, 1, 0});
  }

  SUBCASE("270 degrees") {
    RawTile tile = make_tile(2, 3, 1, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5});
    transform.rotate(tile, 270.0f);
    CHECK(tile.width == 3);
    CHECK(tile.height == 2);
    CHECK(read<unsigned char>(tile, 6) ==
          std::vector<unsigned char>{1, 3, 5, 0, 2, 4});
  }

  SUBCASE("multiband pixels stay together") {
    RawTile tile = make_tile(2, 2, 2, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5, 6, 7});
    transform.rotate(tile, 90.0f);
    CHECK(tile.width == 2);
    CHECK(tile.height == 2);
    CHECK(read<unsigned char>(tile, 8) ==
          std::vector<unsigned char>{4, 5, 0, 1, 6, 7, 2, 3});
  }
}


TEST_CASE("rotate ignores angles that are not multiples of 90") {
  Transform transform;
  RawTile tile = make_tile(2, 3, 1, 8);
  fill_u8(tile, {0, 1, 2, 3, 4, 5});

  transform.rotate(tile, 45.0f);

  CHECK(tile.width == 2);
  CHECK(tile.height == 3);
  CHECK(read<unsigned char>(tile, 6) ==
        std::vector<unsigned char>{0, 1, 2, 3, 4, 5});

  transform.rotate(tile, 360.0f);

  CHECK(tile.width == 2);
  CHECK(tile.height == 3);
  CHECK(read<unsigned char>(tile, 6) ==
        std::vector<unsigned char>{0, 1, 2, 3, 4, 5});

  transform.rotate(tile, 90.1f);

  CHECK(tile.width == 2);
  CHECK(tile.height == 3);
  CHECK(read<unsigned char>(tile, 6) ==
        std::vector<unsigned char>{0, 1, 2, 3, 4, 5});
}


TEST_CASE("greyscale converts 8-bit RGB using luminance weights") {
  Transform transform;
  RawTile tile = make_tile(3, 1, 3, 8);
  fill_u8(tile, {255, 0, 0, 0, 255, 0, 0, 0, 255});

  transform.greyscale(tile);

  CHECK(tile.channels == 1);
  CHECK(tile.bpc == 8);
  CHECK(tile.dataLength == 3);
  CHECK(tile.capacity == 3);
  const std::vector<unsigned char> values = read<unsigned char>(tile, 3);
  CHECK(values[0] == 76);
  CHECK(values[1] == 150);
  CHECK(values[2] == 29);
}


TEST_CASE("greyscale ignores unsupported sample layouts") {
  Transform transform;

  SUBCASE("32-bit floating point RGB") {
    RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {1.0f, 1.0f, 1.0f});
    transform.greyscale(tile);
    CHECK(tile.channels == 1);
    CHECK(tile.bpc == 32);
    CHECK(read<float>(tile, 1)[0] == Approx(1.0f));
  }

  SUBCASE("8-bit RGBA") {
    RawTile tile = make_tile(1, 1, 4, 8);
    fill_u8(tile, {1, 2, 3, 4});
    transform.greyscale(tile);
    CHECK(tile.channels == 4);
    CHECK(read<unsigned char>(tile, 4) ==
          std::vector<unsigned char>{1, 2, 3, 4});
  }
}


TEST_CASE("twist applies colour matrices and changes channel count") {
  Transform transform;

  SUBCASE("identity") {
    RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.2f, 0.4f, 0.6f});
    const std::vector<std::vector<float>> matrix = {
        {1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f}};
    transform.twist(tile, matrix);
    CHECK(tile.channels == 3);
    CHECK(tile.dataLength == 3 * sizeof(float));
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.2));
    CHECK(values[1] == Approx(0.4));
    CHECK(values[2] == Approx(0.6));
  }

  SUBCASE("RGB to greyscale") {
    RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.2f, 0.4f, 0.6f});
    const std::vector<std::vector<float>> matrix = {
        {0.299f, 0.587f, 0.114f}};
    transform.twist(tile, matrix);
    CHECK(tile.channels == 1);
    CHECK(tile.dataLength == sizeof(float));
    const std::vector<float> values = read<float>(tile, 1);
    CHECK(values[0] == Approx(0.363));
  }

  SUBCASE("one band to three") {
    RawTile tile = make_tile(1, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.5f});
    const std::vector<std::vector<float>> matrix = {{1.0f}, {1.0f}, {1.0f}};
    transform.twist(tile, matrix);
    CHECK(tile.channels == 3);
    CHECK(tile.dataLength == 3 * sizeof(float));
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.5));
    CHECK(values[1] == Approx(0.5));
    CHECK(values[2] == Approx(0.5));
  }

  SUBCASE("short rows only use the supplied coefficients") {
    RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.2f, 0.4f, 0.6f});
    const std::vector<std::vector<float>> matrix = {{1.0f}};
    transform.twist(tile, matrix);
    CHECK(tile.channels == 1);
    CHECK(tile.dataLength == sizeof(float));
    const std::vector<float> values = read<float>(tile, 1);
    CHECK(values[0] == Approx(0.2));
  }
}


TEST_CASE("flatten strips extra bands") {
  Transform transform;

  SUBCASE("4 bands to 3") {
    RawTile tile = make_tile(2, 1, 4, 8);
    fill_u8(tile, {1, 2, 3, 4, 5, 6, 7, 8});
    transform.flatten(tile, 3);
    CHECK(tile.channels == 3);
    CHECK(tile.dataLength == 6);
    CHECK(read<unsigned char>(tile, 6) ==
          std::vector<unsigned char>{1, 2, 3, 5, 6, 7});
  }

  SUBCASE("4 bands to 1") {
    RawTile tile = make_tile(2, 1, 4, 8);
    fill_u8(tile, {1, 2, 3, 4, 5, 6, 7, 8});
    transform.flatten(tile, 1);
    CHECK(tile.channels == 1);
    CHECK(tile.dataLength == 2);
    CHECK(read<unsigned char>(tile, 2) == std::vector<unsigned char>{1, 5});
  }

  SUBCASE("cannot increase the band count") {
    RawTile tile = make_tile(1, 1, 3, 8);
    fill_u8(tile, {1, 2, 3});
    transform.flatten(tile, 4);
    CHECK(tile.channels == 3);
    CHECK(tile.dataLength == 3);
    CHECK(read<unsigned char>(tile, 3) ==
          std::vector<unsigned char>{1, 2, 3});
  }
}


TEST_CASE("flip reverses rows and columns") {
  Transform transform;

  SUBCASE("horizontal") {
    RawTile tile = make_tile(2, 2, 1, 8);
    fill_u8(tile, {0, 1, 2, 3});
    transform.flip(tile, 0);
    CHECK(read<unsigned char>(tile, 4) ==
          std::vector<unsigned char>{1, 0, 3, 2});
  }

  SUBCASE("vertical") {
    RawTile tile = make_tile(2, 2, 1, 8);
    fill_u8(tile, {0, 1, 2, 3});
    transform.flip(tile, 2);
    CHECK(read<unsigned char>(tile, 4) ==
          std::vector<unsigned char>{2, 3, 0, 1});
  }

  SUBCASE("multiband horizontal") {
    RawTile tile = make_tile(2, 2, 2, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5, 6, 7});
    transform.flip(tile, 0);
    CHECK(read<unsigned char>(tile, 8) ==
          std::vector<unsigned char>{2, 3, 0, 1, 6, 7, 4, 5});
  }

  SUBCASE("multiband vertical") {
    RawTile tile = make_tile(2, 2, 2, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5, 6, 7});
    transform.flip(tile, 2);
    CHECK(read<unsigned char>(tile, 8) ==
          std::vector<unsigned char>{4, 5, 6, 7, 0, 1, 2, 3});
  }
}


TEST_CASE("histogram counts samples into 12-bit bins") {
  Transform transform;

  SUBCASE("single band") {
    RawTile tile = make_tile(4, 1, 1, 8);
    fill_u8(tile, {0, 0, 1, 255});
    const Histogram histogram = transform.histogram(tile, {}, {});
    REQUIRE(histogram.bits == 12);
    REQUIRE(histogram.bins() == 4096);
    CHECK(histogram.counts[0] == 2);
    CHECK(histogram.counts[16] == 1);
    CHECK(histogram.counts[4095] == 1);
    CHECK(histogram.total == 4);
  }

  SUBCASE("multiband uses the channel average") {
    RawTile tile = make_tile(2, 1, 3, 8);
    fill_u8(tile, {0, 0, 0, 255, 255, 255});
    const Histogram histogram = transform.histogram(tile, {}, {});
    REQUIRE(histogram.bins() == 4096);
    CHECK(histogram.counts[0] == 1);
    CHECK(histogram.counts[4095] == 1);
    CHECK(histogram.total == 2);
  }

  SUBCASE("16-bit data is not modified") {
    RawTile tile = make_tile(2, 1, 1, 16);
    fill_u16(tile, {0, 65535});
    const std::vector<float> max = {65535.0f};
    const std::vector<float> min = {0.0f};
    const Histogram histogram = transform.histogram(tile, max, min);
    REQUIRE(histogram.bins() == 4096);
    CHECK(histogram.counts[0] == 1);
    CHECK(histogram.counts[4095] == 1);
    CHECK(histogram.total == 2);
    CHECK(tile.bpc == 16);
    CHECK(tile.dataLength == 4);
    CHECK(read<unsigned short>(tile, 2) ==
          std::vector<unsigned short>{0, 65535});
  }
}


TEST_CASE("histogram maps NaN floating samples to bin zero") {
  Transform transform;
  RawTile tile = make_tile(3, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {std::numeric_limits<float>::quiet_NaN(), -1.0f, 1.0f});
  const std::vector<float> max = {1.0f};
  const std::vector<float> min = {-1.0f};
  const Histogram histogram = transform.histogram(tile, max, min);
  REQUIRE(histogram.bins() == 4096);
  // NaN is no-data and must deposit at bin 0, like normalize() maps it to
  // output value 0. Before the fix a bare 0.0f was normalized to 0.5 of the
  // [-1,1] range and landed at bin 2047.
  CHECK(histogram.counts[0] == 2);
  CHECK(histogram.counts[2047] == 0);
  CHECK(histogram.counts[4095] == 1);
  CHECK(histogram.total == 3);
}


TEST_CASE("histogram samples the whole tile and flags saturation") {
  Transform transform;

  SUBCASE("256x256 uniform tile") {
    RawTile tile = make_tile(256, 256, 1, 8);
    fill(tile, std::vector<unsigned char>(256 * 256, 255));

    const Histogram histogram = transform.histogram(tile, {}, {});

    CHECK(histogram.total == 65535);
    CHECK(histogram.saturated == true);
    REQUIRE(histogram.bins() == 4096);
    CHECK(histogram.counts[4095] == 65535);
  }

  SUBCASE("non-saturated tile") {
    RawTile tile = make_tile(4, 1, 1, 8);
    fill_u8(tile, {0, 0, 1, 255});

    const Histogram histogram = transform.histogram(tile, {}, {});

    CHECK(histogram.total == 4);
    CHECK(histogram.saturated == false);
  }
}


TEST_CASE("percentileRange trims histogram tails") {
  const unsigned int max_bin = (1u << 12) - 1;

  SUBCASE("unclipped histogram returns the full range") {
    Histogram histogram = make_histogram();
    histogram.counts[0] = 100;
    histogram.counts[max_bin] = 100;
    histogram.total = 200;
    const auto range = histogram.percentileRange(100.0);
    CHECK(range.first == 0);
    CHECK(range.second == max_bin);
  }

  SUBCASE("sparse tails are trimmed from both ends") {
    // Use a 4-bit histogram so the bin indices remain readable
    Histogram histogram = make_histogram(4);
    histogram.counts[0] = 0;
    histogram.counts[1] = 0;
    histogram.counts[2] = 4000;
    histogram.counts[3] = 20000;
    histogram.counts[12] = 20000;
    histogram.counts[13] = 4000;
    histogram.counts[14] = 0;
    histogram.counts[15] = 0;
    histogram.total = 48000;

    // 95% clip: 2.5% of 48000 samples trimmed from each end
    const auto range = histogram.percentileRange(95.0);
    CHECK(range.first == 2);
    CHECK(range.second == 13);
  }

  SUBCASE("clip lands on the boundary bin") {
    Histogram histogram = make_histogram();
    histogram.counts[0] = 100;
    histogram.counts[1] = 100;
    histogram.counts[3] = 9800;
    histogram.total = 10000;

    // 96% clip: 10000 * (100 - 96) / 200 = 200 samples trimmed from each end,
    // stopping on the first bin whose cumulative count reaches the target
    const auto range = histogram.percentileRange(96.0);
    CHECK(range.first == 1);
    CHECK(range.second == 3);
  }

  SUBCASE("flat images are never clipped") {
    Histogram histogram = make_histogram();
    histogram.counts[7] = 5000;
    histogram.total = 5000;
    const auto range = histogram.percentileRange(95.0);
    CHECK(range.first == 0);
    CHECK(range.second == max_bin);
  }

  SUBCASE("real uniform tile is unclipped") {
    RawTile tile = make_tile(16, 16, 1, 8);
    fill(tile, std::vector<unsigned char>(16 * 16, 128));
    Transform transform;
    const Histogram histogram = transform.histogram(tile, {}, {});
    const auto range = histogram.percentileRange(90.0);
    CHECK(range.first == 0);
    CHECK(range.second == max_bin);
  }

  SUBCASE("empty histogram") {
    Histogram histogram;
    const auto range = histogram.percentileRange(90.0);
    CHECK(range.first == 0);
    CHECK(range.second == 0);
  }
}


TEST_CASE("percentileStretch maps the trimmed range into sample units") {
  // 4-bit histogram with sparse tails: 95% clip trims 2.5% from each end,
  // giving the trimmed bin range (2, 13) as in the percentileRange test
  Histogram histogram = make_histogram(4);
  histogram.counts[0] = 0;
  histogram.counts[1] = 0;
  histogram.counts[2] = 4000;
  histogram.counts[3] = 20000;
  histogram.counts[12] = 20000;
  histogram.counts[13] = 4000;
  histogram.counts[14] = 0;
  histogram.counts[15] = 0;
  histogram.total = 48000;

  SUBCASE("fixed-point samples overwrite min and max in native range") {
    std::vector<float> min(3, 0.0f);
    std::vector<float> max(3, 255.0f);
    const auto range = histogram.percentileStretch(95.0, true, 8, 3, min, max);
    CHECK(range.first == 2);
    CHECK(range.second == 13);
    // scale = (2^8 - 1) / 15 = 17, so the bounds are 34 and 221 in every channel
    CHECK(min[0] == Approx(34.0f));
    CHECK(min[1] == Approx(34.0f));
    CHECK(min[2] == Approx(34.0f));
    CHECK(max[0] == Approx(221.0f));
    CHECK(max[1] == Approx(221.0f));
    CHECK(max[2] == Approx(221.0f));
  }

  SUBCASE("floating-point samples fold into the existing range") {
    std::vector<float> min(3, 2.0f);
    std::vector<float> max(3, 12.0f);
    // bpc is unused for floating-point samples
    const auto range = histogram.percentileStretch(95.0, false, 0, 3, min, max);
    CHECK(range.first == 2);
    CHECK(range.second == 13);
    // f0 = 2/15, f1 = 13/15 folded into the [2,12] span
    const float span = 10.0f;
    CHECK(min[1] == Approx(2.0f + (2.0f / 15.0f) * span));
    CHECK(max[1] == Approx(2.0f + (13.0f / 15.0f) * span));
  }
}


TEST_CASE("threshold finds the Otsu split") {
  Transform transform;

  SUBCASE("two well separated peaks") {
    Histogram histogram = make_histogram();
    histogram.counts[10 * 16] = 100;
    histogram.counts[200 * 16] = 100;
    histogram.total = 200;
    // Every split across the empty gap maximizes between-class variance: the
    // tie is broken to the top of the gap (the last maximal bin) so the lower
    // peak is classified as background.
    CHECK(transform.threshold(histogram) == Approx(3199.0f / 4095.0f));
  }

  SUBCASE("bimodal peaks at the range extremes avoid threshold zero") {
    Histogram histogram = make_histogram();
    histogram.counts[0] = 100;
    histogram.counts[4095] = 100;
    histogram.total = 200;
    // The first maximal bin would be bin 0, giving threshold 0 and an
    // all-white binary() output; the top of the gap gives a real split.
    CHECK(transform.threshold(histogram) == Approx(4094.0f / 4095.0f));
  }

  SUBCASE("single populated bin") {
    Histogram histogram = make_histogram();
    histogram.counts[50 * 16] = 10;
    histogram.total = 10;
    CHECK(transform.threshold(histogram) == Approx(0.0f));
  }

  SUBCASE("empty histogram") {
    Histogram histogram;
    CHECK(transform.threshold(histogram) == Approx(0.0f));
  }
}


TEST_CASE("binary converts images to bi-level") {
  Transform transform;
  const float threshold = 128.0f / 255.0f;

  SUBCASE("RGB input") {
    RawTile tile = make_tile(2, 1, 3, 8);
    fill_u8(tile, {0, 0, 0, 255, 255, 255});
    transform.binary(tile, threshold);
    CHECK(tile.channels == 1);
    CHECK(tile.dataLength == 2);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{0, 255});
  }

  SUBCASE("single band input") {
    RawTile tile = make_tile(3, 1, 1, 8);
    fill_u8(tile, {0, 100, 200});
    transform.binary(tile, threshold);
    CHECK(read<unsigned char>(tile, 3) ==
          std::vector<unsigned char>{0, 0, 255});
  }

  SUBCASE("sub-sample thresholds round instead of truncating") {
    // 16/4095 of the 8-bit scale is 0.996 of a sample: truncation gives t = 0
    // and bleaches the whole image white; rounding gives t = 1.
    RawTile tile = make_tile(3, 1, 1, 8);
    fill_u8(tile, {0, 5, 255});
    transform.binary(tile, 16.0f / 4095.0f);
    CHECK(read<unsigned char>(tile, 3) ==
          std::vector<unsigned char>{0, 255, 255});
  }

  SUBCASE("threshold zero makes everything white") {
    RawTile tile = make_tile(2, 1, 3, 8);
    fill_u8(tile, {0, 0, 0, 255, 255, 255});
    transform.binary(tile, 0.0f);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{255, 255});
  }

  SUBCASE("floating point input") {
    RawTile tile = make_tile(2, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.1f, 0.9f});
    transform.binary(tile, threshold);
    CHECK(tile.bpc == 32);
    CHECK(tile.channels == 1);
    CHECK(read<float>(tile, 2) == std::vector<float>{0.0f, 1.0f});
  }
}


TEST_CASE("normalize maps non-finite float values") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {std::numeric_limits<float>::quiet_NaN(),
                    std::numeric_limits<float>::infinity(),
                    -std::numeric_limits<float>::infinity(),
                    1.0f});
  const std::vector<float> max = {2.0f};
  const std::vector<float> min = {0.0f};
  transform.normalize(tile, max, min);
  CHECK(read<float>(tile, 4) == std::vector<float>{0.0f, 1.0f, 0.0f, 0.5f});
}

TEST_CASE("normalize sanitizes non-finite values inside the [0,1] fast path") {
  Transform transform;
  RawTile tile = make_tile(5, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {std::numeric_limits<float>::quiet_NaN(),
                    std::numeric_limits<float>::infinity(),
                    -std::numeric_limits<float>::infinity(),
                    0.25f, 1.0f});
  const std::vector<float> max = {1.0f};
  const std::vector<float> min = {0.0f};
  transform.normalize(tile, max, min);
  CHECK(read<float>(tile, 5) == std::vector<float>{0.0f, 1.0f, 0.0f, 0.25f, 1.0f});
}


TEST_CASE("normalize maps degenerate ranges to zero instead of exploding") {
  Transform transform;
  RawTile tile = make_tile(3, 1, 1, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {0.5f, 0.5f, 1.0f});
  // A zero-width range: off-centre samples must collapse to 0 rather than
  // scaling by 1e30, which would blow 1.0f up to 5e29.
  const std::vector<float> max = {0.5f};
  const std::vector<float> min = {0.5f};
  transform.normalize(tile, max, min);
  CHECK(read<float>(tile, 3) == std::vector<float>{0.0f, 0.0f, 0.0f});
}


TEST_CASE("normalize keeps ownership of caller-managed float buffer") {
  Transform transform;
  RawTile tile(0, 0, 0, 0, 2, 1, 1, 32);
  tile.sampleType = SampleType::FLOATINGPOINT;
  std::vector<float> backing{0.25f, 0.75f};
  tile.data = backing.data();
  tile.dataLength = tile.capacity =
      static_cast<uint32_t>(backing.size() * sizeof(float));
  tile.memoryManaged = false;   // caller-owned: destructor must not free it

  // In-place 32-bit float path: normalize must run over the existing buffer
  const std::vector<float> max = {1.0f};
  const std::vector<float> min = {0.0f};
  transform.normalize(tile, max, min);

  CHECK(tile.memoryManaged == false);
  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
  CHECK(tile.data == backing.data());
  CHECK(read<float>(tile, 2) == std::vector<float>{0.25f, 0.75f});
}



TEST_CASE("greyscale works for floating point images") {
  Transform transform;
  RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {1.0f, 0.0f, 0.0f});
  transform.greyscale(tile);
  CHECK(tile.channels == 1);
  CHECK(read<float>(tile, 1)[0] == Approx(0.299f));
}


TEST_CASE("equalize maps samples through the cumulative histogram") {
  Transform transform;

  SUBCASE("two levels") {
    RawTile tile = make_tile(2, 1, 1, 8);
    fill_u8(tile, {0, 255});
    Histogram histogram = make_histogram();
    histogram.counts[0] = 1;
    histogram.counts[4095] = 1;
    histogram.total = 2;
    transform.equalize(tile, histogram);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{0, 255});
  }

  SUBCASE("non-zero first bin") {
    RawTile tile = make_tile(2, 1, 1, 8);
    fill_u8(tile, {10, 200});
    Histogram histogram = make_histogram();
    histogram.counts[160] = 1;
    histogram.counts[3200] = 1;
    histogram.total = 2;
    transform.equalize(tile, histogram);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{0, 255});
  }

  SUBCASE("multiband") {
    RawTile tile = make_tile(2, 1, 2, 8);
    fill_u8(tile, {0, 255, 0, 255});
    Histogram histogram = make_histogram();
    histogram.counts[0] = 2;
    histogram.counts[4095] = 2;
    histogram.total = 4;
    transform.equalize(tile, histogram);
    CHECK(read<unsigned char>(tile, 4) ==
          std::vector<unsigned char>{0, 255, 0, 255});
  }

  SUBCASE("16-bit output is not reduced to 8 bits") {
    RawTile tile = make_tile(2, 1, 1, 16);
    fill_u16(tile, {0, 65535});
    Histogram histogram = make_histogram();
    histogram.counts[0] = 1;
    histogram.counts[4095] = 1;
    histogram.total = 2;
    transform.equalize(tile, histogram);
    CHECK(read<unsigned short>(tile, 2) ==
          std::vector<unsigned short>{0, 65535});
  }

  SUBCASE("histogram counts need not match the tile size") {
    RawTile tile = make_tile(2, 1, 1, 8);
    fill_u8(tile, {10, 200});
    Histogram histogram = make_histogram();
    histogram.counts[160] = 100;
    histogram.counts[3200] = 300;
    histogram.total = 400;
    transform.equalize(tile, histogram);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{0, 255});
  }

  SUBCASE("single populated bin is left unchanged") {
    RawTile tile = make_tile(2, 1, 1, 8);
    fill_u8(tile, {50, 50});
    Histogram histogram = make_histogram();
    histogram.counts[800] = 100;
    histogram.total = 100;
    transform.equalize(tile, histogram);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{50, 50});
  }

  SUBCASE("histogram deposit matches the equalize read geometry") {
    // 50 -> bin position 802.94, 200 -> 3211.76. Rounding the deposit would
    // file 50 in bin 803 and 200 in bin 3212, capping the equalized maximum
    // at ~195 (the reported field artefact); the floor-anchored [b, b+1)
    // deposit matches equalize_typed's reader and maps {50, 200} to full range.
    RawTile tile = make_tile(2, 1, 1, 8);
    fill_u8(tile, {50, 200});
    Histogram histogram = transform.histogram(tile, {}, {});
    transform.equalize(tile, histogram);
    CHECK(read<unsigned char>(tile, 2) ==
          std::vector<unsigned char>{0, 255});
  }
}


TEST_CASE("convolution applies square kernels") {
  Transform transform;

  SUBCASE("identity kernel") {
    RawTile tile = make_tile(3, 3, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f,
                     0.6f, 0.7f, 0.8f});
    const std::vector<float> original = read<float>(tile, 9);
    const std::vector<float> kernel = {0.0f, 0.0f, 0.0f,
                                       0.0f, 1.0f, 0.0f,
                                       0.0f, 0.0f, 0.0f};
    transform.convolution(tile, kernel);
    const std::vector<float> values = read<float>(tile, 9);
    for (std::size_t i = 0; i < values.size(); ++i) {
      CHECK(values[i] == Approx(original[i]));
    }
  }

  SUBCASE("mean kernel preserves a constant image") {
    RawTile tile = make_tile(2, 2, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.5f, 0.5f, 0.5f, 0.5f});
    const std::vector<float> kernel = {1.0f / 9.0f, 1.0f / 9.0f,
                                       1.0f / 9.0f, 1.0f / 9.0f,
                                       1.0f / 9.0f, 1.0f / 9.0f,
                                       1.0f / 9.0f, 1.0f / 9.0f,
                                       1.0f / 9.0f};
    transform.convolution(tile, kernel);
    const std::vector<float> values = read<float>(tile, 4);
    for (float value : values) CHECK(value == Approx(0.5));
  }
}


TEST_CASE("mean calculates per-channel averages") {
  Transform transform;

  SUBCASE("two bands") {
    RawTile tile = make_tile(2, 2, 2, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 1.0f, 1.0f, 3.0f, 2.0f, 5.0f, 3.0f, 7.0f});
    const std::vector<float> values = transform.mean(tile);
    REQUIRE(values.size() == 2);
    CHECK(values[0] == Approx(1.5));
    CHECK(values[1] == Approx(4.0));
  }

  SUBCASE("single band") {
    RawTile tile = make_tile(4, 1, 1, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 1.0f, 2.0f, 3.0f});
    const std::vector<float> values = transform.mean(tile);
    REQUIRE(values.size() == 1);
    CHECK(values[0] == Approx(1.5));
  }
}


TEST_CASE("covariance calculates inter-band statistics") {
  Transform transform;

  SUBCASE("two bands") {
    RawTile tile = make_tile(2, 1, 2, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 0.0f, 1.0f, 1.0f});
    const std::vector<float> means = transform.mean(tile);
    const std::vector<float> covariance = transform.covariance(tile, means);
    REQUIRE(covariance.size() == 4);
    CHECK(covariance[0] == Approx(0.5));
    CHECK(covariance[1] == Approx(0.5));
    CHECK(covariance[2] == Approx(0.5));
    CHECK(covariance[3] == Approx(0.5));
  }

  SUBCASE("three bands") {
    RawTile tile = make_tile(2, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f});
    const std::vector<float> means = transform.mean(tile);
    const std::vector<float> covariance = transform.covariance(tile, means);
    REQUIRE(covariance.size() == 9);
    for (std::size_t i = 0; i < covariance.size(); ++i) {
      CHECK(covariance[i] == Approx(0.5));
    }
  }

  SUBCASE("a single pixel has zero covariance") {
    RawTile tile = make_tile(1, 1, 2, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {1.0f, 2.0f});
    const std::vector<float> means = transform.mean(tile);
    const std::vector<float> covariance = transform.covariance(tile, means);
    REQUIRE(covariance.size() == 4);
    for (float value : covariance) CHECK(value == Approx(0.0));
  }
}


TEST_CASE("eigenvectors returns eigenvalues and row-wise vectors") {
  Transform transform;
  const std::vector<float> covariance = {2.0f, 0.0f, 0.0f, 1.0f};

  const std::vector<std::vector<float>> eigen =
      transform.eigenvectors(covariance);

#ifdef HAVE_EIGEN3
  REQUIRE(eigen.size() == 2);
  REQUIRE(eigen[0].size() == 2);
  REQUIRE(eigen[1].size() == 4);

  CHECK(eigen[0][0] == Approx(1.0));
  CHECK(eigen[0][1] == Approx(2.0));

  const float v00 = eigen[1][0];
  const float v01 = eigen[1][1];
  const float v10 = eigen[1][2];
  const float v11 = eigen[1][3];
  CHECK(v00 * v00 + v01 * v01 == Approx(1.0));
  CHECK(v10 * v10 + v11 * v11 == Approx(1.0));
  CHECK(v00 * v10 + v01 * v11 == Approx(0.0).epsilon(1e-5));
#else
  CHECK(eigen.empty());
#endif
}


TEST_CASE("pca projects floating point data into the unit range") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 3, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f,
                    0.7f, 0.8f, 0.9f, 0.2f, 0.4f, 0.6f});
  const std::vector<float> means = transform.mean(tile);
  const std::vector<float> covariance = transform.covariance(tile, means);
  const std::vector<std::vector<float>> eigen =
      transform.eigenvectors(covariance);

  transform.pca(tile, eigen, means);

  CHECK(tile.channels == 3);
  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
  CHECK(tile.dataLength == 12 * sizeof(float));
  CHECK(all_in_unit_range(tile));
}


TEST_CASE("pca ignores invalid statistics and non-float data") {
  Transform transform;

  SUBCASE("empty eigenvectors") {
    RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.1f, 0.2f, 0.3f});
    const std::vector<std::vector<float>> eigen;
    const std::vector<float> means;
    transform.pca(tile, eigen, means);
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.1));
    CHECK(values[1] == Approx(0.2));
    CHECK(values[2] == Approx(0.3));
  }

  SUBCASE("8-bit data") {
    RawTile tile = make_tile(1, 1, 3, 8);
    fill_u8(tile, {1, 2, 3});
    const std::vector<std::vector<float>> eigen = {{1.0f}, {1.0f}};
    const std::vector<float> means = {0.0f};
    transform.pca(tile, eigen, means);
    CHECK(tile.bpc == 8);
    CHECK(read<unsigned char>(tile, 3) ==
          std::vector<unsigned char>{1, 2, 3});
  }
}


TEST_CASE("decorrelation stretches floating point data into the unit range") {
  Transform transform;
  RawTile tile = make_tile(4, 1, 3, 32, SampleType::FLOATINGPOINT);
  fill_float(tile, {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f,
                    0.7f, 0.8f, 0.9f, 0.2f, 0.4f, 0.6f});
  const std::vector<float> means = transform.mean(tile);
  const std::vector<float> covariance = transform.covariance(tile, means);
  const std::vector<std::vector<float>> eigen =
      transform.eigenvectors(covariance);

  transform.decorrelation(tile, eigen, means, covariance);

  CHECK(tile.channels == 3);
  CHECK(tile.bpc == 32);
  CHECK(tile.sampleType == SampleType::FLOATINGPOINT);
  CHECK(tile.dataLength == 12 * sizeof(float));
  CHECK(all_in_unit_range(tile));
}


TEST_CASE("decorrelation ignores invalid statistics and non-float data") {
  Transform transform;

  SUBCASE("empty statistics") {
    RawTile tile = make_tile(1, 1, 3, 32, SampleType::FLOATINGPOINT);
    fill_float(tile, {0.1f, 0.2f, 0.3f});
    const std::vector<std::vector<float>> eigen;
    const std::vector<float> means;
    const std::vector<float> covariance;
    transform.decorrelation(tile, eigen, means, covariance);
    const std::vector<float> values = read<float>(tile, 3);
    CHECK(values[0] == Approx(0.1));
    CHECK(values[1] == Approx(0.2));
    CHECK(values[2] == Approx(0.3));
  }

  SUBCASE("8-bit data") {
    RawTile tile = make_tile(1, 1, 3, 8);
    fill_u8(tile, {1, 2, 3});
    const std::vector<std::vector<float>> eigen = {{1.0f}, {1.0f}};
    const std::vector<float> means = {0.0f};
    const std::vector<float> covariance = {1.0f};
    transform.decorrelation(tile, eigen, means, covariance);
    CHECK(tile.bpc == 8);
    CHECK(read<unsigned char>(tile, 3) ==
          std::vector<unsigned char>{1, 2, 3});
  }
}


TEST_CASE("interpolation wrappers resize fixed point tiles") {
  Transform transform;

  struct Method {
    const char* name;
    void (Transform::*run)(RawTile&, unsigned int, unsigned int);
  };
  const Method methods[] = {
      {"nearest", &Transform::interpolate_nearestneighbour},
      {"bilinear", &Transform::interpolate_bilinear},
      {"bicubic", &Transform::interpolate_bicubic},
      {"lanczos2", &Transform::interpolate_lanczos2},
      {"lanczos3", &Transform::interpolate_lanczos3}};

  for (const Method& method : methods) {
    INFO("method: " << method.name);
    RawTile tile = make_tile(4, 4, 3, 8);
    fill_u8(tile, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
                   12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
                   24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
                   36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47});

    (transform.*method.run)(tile, 2, 2);

    CHECK(tile.width == 2);
    CHECK(tile.height == 2);
    CHECK(tile.channels == 3);
    CHECK(tile.bpc == 8);
    CHECK(tile.dataLength == 2 * 2 * 3);
    CHECK(tile.capacity == tile.dataLength);
  }
}


TEST_CASE("interpolation wrappers handle 16-bit data") {
  Transform transform;
  RawTile tile = make_tile(4, 4, 1, 16);
  std::vector<unsigned int> values(16);
  for (unsigned int i = 0; i < values.size(); ++i) values[i] = i * 4096;
  fill_u16(tile, values);

  transform.interpolate_bilinear(tile, 2, 2);

  CHECK(tile.width == 2);
  CHECK(tile.height == 2);
  CHECK(tile.bpc == 16);
  CHECK(tile.dataLength == 2 * 2 * sizeof(unsigned short));
  CHECK(tile.capacity == tile.dataLength);
}


TEST_CASE("interpolation wrappers ignore zero-sized targets") {
  Transform transform;
  RawTile tile = make_tile(4, 4, 1, 8);
  fill_u8(tile, std::vector<unsigned int>(16, 7));

  transform.interpolate_nearestneighbour(tile, 0, 2);

  CHECK(tile.width == 4);
  CHECK(tile.height == 4);
  CHECK(tile.dataLength == 16);
}
