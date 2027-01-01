// Unit tests for RawTile buffer ownership and Compressor buffer resizing.
//
// Build and run with the Makefile in this directory:
//   make test_buffer
//   ./test_buffer
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "Compressor.h"
#include "RawTile.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace {

void use_borrowed_buffer(RawTile& tile, unsigned char* data,
                         std::size_t length) {
  tile.data = data;
  tile.dataLength = static_cast<uint32_t>(length);
  tile.capacity = static_cast<uint32_t>(length);
  tile.memoryManaged = false;
}

}  // namespace


TEST_CASE("RawTile copy assignment drops a borrowed pointer for empty source") {
  unsigned char external[4] = {1, 2, 3, 4};
  RawTile destination(1, 0, 0, 0, 4, 1, 1, 8);
  use_borrowed_buffer(destination, external, sizeof(external));

  RawTile empty(2, 0, 0, 0, 4, 1, 1, 8);
  REQUIRE(empty.data == NULL);

  destination = empty;

  CHECK(destination.tileNum == 2);
  CHECK(destination.data == NULL);
  CHECK(destination.dataLength == 0);
  CHECK(destination.memoryManaged == true);
}


TEST_CASE("RawTile move assignment drops a borrowed pointer for empty source") {
  unsigned char external[4] = {1, 2, 3, 4};
  RawTile destination(1, 0, 0, 0, 4, 1, 1, 8);
  use_borrowed_buffer(destination, external, sizeof(external));

  RawTile empty(2, 0, 0, 0, 4, 1, 1, 8);
  REQUIRE(empty.data == NULL);

  destination = std::move(empty);

  CHECK(destination.tileNum == 2);
  CHECK(destination.data == NULL);
  CHECK(destination.dataLength == 0);
  CHECK(destination.memoryManaged == true);
}


TEST_CASE("RawTile copy assignment deep-copies borrowed data") {
  unsigned char external[4] = {1, 2, 3, 4};
  RawTile source(1, 0, 0, 0, 4, 1, 1, 8);
  use_borrowed_buffer(source, external, sizeof(external));

  RawTile destination(2, 0, 0, 0, 4, 1, 1, 8);
  destination.allocate(8);
  destination.dataLength = 8;
  std::memset(destination.data, 9, 8);

  destination = source;

  REQUIRE(destination.data != NULL);
  CHECK(destination.data != external);
  CHECK(destination.memoryManaged == true);
  CHECK(destination.dataLength == sizeof(external));
  CHECK(std::memcmp(destination.data, external, sizeof(external)) == 0);

  external[0] = 42;
  CHECK(static_cast<unsigned char*>(destination.data)[0] == 1);
  CHECK(source.data == external);
  CHECK(source.memoryManaged == false);
  CHECK(source.dataLength == sizeof(external));
}


TEST_CASE("RawTile move assignment deep-copies borrowed data") {
  unsigned char external[4] = {1, 2, 3, 4};
  RawTile source(1, 0, 0, 0, 4, 1, 1, 8);
  use_borrowed_buffer(source, external, sizeof(external));

  RawTile destination(2, 0, 0, 0, 4, 1, 1, 8);
  destination.allocate(8);
  destination.dataLength = 8;
  std::memset(destination.data, 9, 8);

  destination = std::move(source);

  REQUIRE(destination.data != NULL);
  CHECK(destination.data != external);
  CHECK(destination.memoryManaged == true);
  CHECK(destination.dataLength == sizeof(external));
  CHECK(std::memcmp(destination.data, external, sizeof(external)) == 0);

  external[0] = 42;
  CHECK(static_cast<unsigned char*>(destination.data)[0] == 1);
  CHECK(source.data == external);
  CHECK(source.memoryManaged == false);
  CHECK(source.dataLength == sizeof(external));
}


TEST_CASE("Compressor buffer grows and preserves its initialized prefix") {
  unsigned char* buffer = NULL;
  std::size_t size = 0;

  REQUIRE(Compressor::resizeBuffer(&buffer, &size, 64, 0));
  REQUIRE(buffer != NULL);
  CHECK(size >= 64);

  for (std::size_t i = 0; i < size; ++i)
    buffer[i] = static_cast<unsigned char>(i & 0xFFu);
  const std::size_t old_size = size;
  const std::size_t needed = old_size + 1;

  REQUIRE(Compressor::resizeBuffer(&buffer, &size, needed, old_size));
  REQUIRE(buffer != NULL);
  CHECK(size >= needed);

  bool prefix_preserved = true;
  for (std::size_t i = 0; i < old_size; ++i) {
    if (buffer[i] != static_cast<unsigned char>(i & 0xFFu)) {
      prefix_preserved = false;
      break;
    }
  }
  CHECK(prefix_preserved);

  delete[] buffer;
}


TEST_CASE("Compressor buffer resize is a no-op when capacity is sufficient") {
  unsigned char* buffer = NULL;
  std::size_t size = 0;

  REQUIRE(Compressor::resizeBuffer(&buffer, &size, 64, 0));
  REQUIRE(buffer != NULL);
  buffer[0] = 0xAB;
  buffer[15] = 0xCD;

  unsigned char* const original = buffer;
  const std::size_t original_size = size;

  CHECK(Compressor::resizeBuffer(&buffer, &size, 64, 16));
  CHECK(buffer == original);
  CHECK(size == original_size);
  CHECK(buffer[0] == 0xAB);
  CHECK(buffer[15] == 0xCD);

  delete[] buffer;
}


TEST_CASE("Compressor buffer resize rejects preserve beyond allocated size") {
  unsigned char* buffer = NULL;
  std::size_t size = 0;

  CHECK_FALSE(Compressor::resizeBuffer(&buffer, &size, 64, 1));
  CHECK(buffer == NULL);
  CHECK(size == 0);

  REQUIRE(Compressor::resizeBuffer(&buffer, &size, 64, 0));
  REQUIRE(buffer != NULL);
  buffer[0] = 0x5A;

  unsigned char* const original = buffer;
  const std::size_t original_size = size;

  CHECK_FALSE(Compressor::resizeBuffer(&buffer, &size, original_size + 1,
                                       original_size + 1));
  CHECK(buffer == original);
  CHECK(size == original_size);
  CHECK(buffer[0] == 0x5A);

  delete[] buffer;
}


TEST_CASE("Compressor buffer resize rejects size overflow") {
  unsigned char* buffer = NULL;
  std::size_t size = 0;

  REQUIRE(Compressor::resizeBuffer(&buffer, &size, 64, 0));
  REQUIRE(buffer != NULL);
  buffer[0] = 0x5A;

  unsigned char* const original = buffer;
  const std::size_t original_size = size;

  CHECK_FALSE(Compressor::resizeBuffer(
      &buffer, &size, std::numeric_limits<std::size_t>::max(), original_size));
  CHECK(buffer == original);
  CHECK(size == original_size);
  CHECK(buffer[0] == 0x5A);

  delete[] buffer;
}
