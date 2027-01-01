// Unit tests for the LRU tile Cache.
//
// Build and run with the Makefile in this directory:
//   make test_cache
//   ./test_cache
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "Cache.h"

#include <cstddef>
#include <cstring>
#include <string>

namespace {

RawTile make_tile(const std::string& filename, unsigned int size,
                  int resolution = 0, int tile = 0, int h = 0, int v = 0,
                  ImageEncoding compression = ImageEncoding::RAW,
                  int quality = 0, time_t timestamp = 0,
                  unsigned char fill = 0, unsigned int bpc = 8,
                  SampleType sample_type = SampleType::FIXEDPOINT) {
  RawTile result(tile, resolution, h, v, 1, 1, 1, bpc);
  result.filename = filename;
  result.sampleType = sample_type;
  result.allocate(size);
  result.dataLength = size;
  std::memset(result.data, fill, size);
  result.compressionType = compression;
  result.quality = quality;
  result.timestamp = timestamp;
  return result;
}

RawTile* find(Cache& cache, const std::string& filename, int resolution = 0,
              int tile = 0, int h = 0, int v = 0,
              ImageEncoding compression = ImageEncoding::RAW, int quality = 0) {
  return cache.getTile(filename, resolution, tile, h, v, compression, quality);
}

}  // namespace


TEST_CASE("Cache inserts and retrieves a tile") {
  Cache cache(1.0f);
  RawTile tile = make_tile("image.tif", 100, 2, 3, 4, 5,
                           ImageEncoding::JPEG, 80, 1234, 'x');

  cache.insert(tile);

  CHECK(cache.getNumElements() == 1);
  CHECK(cache.getMemorySize() > 0.0f);

  RawTile* cached = find(cache, "image.tif", 2, 3, 4, 5,
                         ImageEncoding::JPEG, 80);
  REQUIRE(cached != nullptr);
  CHECK(cached->dataLength == 100);
  CHECK(cached->timestamp == 1234);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'x');
}


TEST_CASE("Cache treats every key field as part of the key") {
  Cache cache(1.0f);
  cache.insert(make_tile("image.tif", 10));
  cache.insert(make_tile("image.tif", 10, 1));
  cache.insert(make_tile("image.tif", 10, 0, 1));
  cache.insert(make_tile("image.tif", 10, 0, 0, 1));
  cache.insert(make_tile("image.tif", 10, 0, 0, 0, 1));
  cache.insert(make_tile("image.tif", 10, 0, 0, 0, 0, ImageEncoding::JPEG));
  cache.insert(make_tile("image.tif", 10, 0, 0, 0, 0, ImageEncoding::RAW, 10));
  cache.insert(make_tile("other.tif", 10));

  CHECK(cache.getNumElements() == 8);
  CHECK(find(cache, "image.tif") != nullptr);
  CHECK(find(cache, "image.tif", 1) != nullptr);
  CHECK(find(cache, "image.tif", 0, 1) != nullptr);
  CHECK(find(cache, "image.tif", 0, 0, 1) != nullptr);
  CHECK(find(cache, "image.tif", 0, 0, 0, 1) != nullptr);
  CHECK(find(cache, "image.tif", 0, 0, 0, 0, ImageEncoding::JPEG) != nullptr);
  CHECK(find(cache, "image.tif", 0, 0, 0, 0, ImageEncoding::RAW, 10) != nullptr);
  CHECK(find(cache, "other.tif") != nullptr);

  CHECK(find(cache, "image.tif", 9) == nullptr);
  CHECK(find(cache, "image.tif", 0, 0, 0, 0, ImageEncoding::PNG) == nullptr);
  CHECK(find(cache, "image.tif", 0, 0, 0, 0, ImageEncoding::RAW, 9) == nullptr);
}


TEST_CASE("Cache ignores bit depth and sample type") {
  Cache cache(1.0f);

  cache.insert(make_tile("image.tif", 8, 0, 0, 0, 0, ImageEncoding::RAW, 0, 0,
                         'a', 32, SampleType::FIXEDPOINT));
  cache.insert(make_tile("image.tif", 16, 0, 0, 0, 0, ImageEncoding::RAW, 0, 0,
                         'b', 32, SampleType::FLOATINGPOINT));
  cache.insert(make_tile("image.tif", 4, 0, 0, 0, 0, ImageEncoding::RAW, 0, 0,
                         'c', 16, SampleType::FIXEDPOINT));

  CHECK(cache.getNumElements() == 1);

  RawTile* cached = find(cache, "image.tif");
  REQUIRE(cached != nullptr);
  CHECK(cached->dataLength == 8);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'a');
}


TEST_CASE("Cache compares filenames by value") {
  Cache cache(1.0f);
  cache.insert(make_tile("image.tif", 10, 0, 0, 0, 0, ImageEncoding::RAW, 0,
                         0, 'a'));

  const std::string same_name = "image.tif";
  RawTile* cached = find(cache, same_name);
  REQUIRE(cached != nullptr);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'a');
}


TEST_CASE("Cache replaces stale entries using timestamps") {
  Cache cache(1.0f);

  cache.insert(make_tile("image.tif", 1, 0, 0, 0, 0, ImageEncoding::RAW, 0,
                         100, 'A'));
  cache.insert(make_tile("image.tif", 1, 0, 0, 0, 0, ImageEncoding::RAW, 0,
                         200, 'B'));

  CHECK(cache.getNumElements() == 1);
  RawTile* cached = find(cache, "image.tif");
  REQUIRE(cached != nullptr);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'B');

  cache.insert(make_tile("image.tif", 1, 0, 0, 0, 0, ImageEncoding::RAW, 0,
                         150, 'C'));
  cached = find(cache, "image.tif");
  REQUIRE(cached != nullptr);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'B');

  cache.insert(make_tile("image.tif", 1, 0, 0, 0, 0, ImageEncoding::RAW, 0,
                         200, 'D'));
  cached = find(cache, "image.tif");
  REQUIRE(cached != nullptr);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'B');

  cache.insert(make_tile("image.tif", 1, 0, 0, 0, 0, ImageEncoding::RAW, 0,
                         201, 'E'));
  cached = find(cache, "image.tif");
  REQUIRE(cached != nullptr);
  CHECK(static_cast<unsigned char*>(cached->data)[0] == 'E');
}


TEST_CASE("Cache evicts the least recently used tile") {
  Cache cache(0.1f);

  cache.insert(make_tile("A.tif", 30000));
  cache.insert(make_tile("B.tif", 30000));
  cache.insert(make_tile("C.tif", 30000));
  CHECK(cache.getNumElements() == 3);

  REQUIRE(find(cache, "A.tif") != nullptr);

  cache.insert(make_tile("D.tif", 30000));

  CHECK(cache.getNumElements() == 3);
  CHECK(find(cache, "A.tif") != nullptr);
  CHECK(find(cache, "B.tif") == nullptr);
  CHECK(find(cache, "C.tif") != nullptr);
  CHECK(find(cache, "D.tif") != nullptr);
}


TEST_CASE("Cache rejects tiles larger than the cache") {
  Cache cache(0.01f);

  cache.insert(make_tile("small.tif", 1000));
  cache.insert(make_tile("huge.tif", 20000));

  CHECK(cache.getNumElements() == 1);
  CHECK(find(cache, "small.tif") != nullptr);
  CHECK(find(cache, "huge.tif") == nullptr);
}


TEST_CASE("Cache with zero capacity stores nothing") {
  Cache cache(0.0f);

  cache.insert(make_tile("image.tif", 10));

  CHECK(cache.getNumElements() == 0);
  CHECK(cache.getMemorySize() == 0.0f);
  CHECK(find(cache, "image.tif") == nullptr);
}


TEST_CASE("Cache clear removes all entries") {
  Cache cache(1.0f);
  cache.insert(make_tile("A.tif", 10));
  cache.insert(make_tile("B.tif", 10));

  REQUIRE(cache.getNumElements() == 2);
  REQUIRE(cache.getMemorySize() > 0.0f);

  cache.clear();

  CHECK(cache.getNumElements() == 0);
  CHECK(cache.getMemorySize() == 0.0f);
  CHECK(find(cache, "A.tif") == nullptr);
  CHECK(find(cache, "B.tif") == nullptr);
}
