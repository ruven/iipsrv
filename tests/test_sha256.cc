// Unit tests for the SHA-256 implementation in SHA256.h.
//
// Build and run with the Makefile in this directory:
//   make test_sha256
//   ./test_sha256
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "SHA256.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

std::string to_hex(const uint8_t* bytes, std::size_t length) {
  static const char digits[] = "0123456789abcdef";
  std::string result;
  result.reserve(length * 2);
  for (std::size_t i = 0; i < length; ++i) {
    result.push_back(digits[bytes[i] >> 4]);
    result.push_back(digits[bytes[i] & 0x0f]);
  }
  return result;
}

std::string hash_bytes(const std::string& data) {
  sha256::Context context;
  sha256::init(context);
  sha256::update(context,
                 reinterpret_cast<const uint8_t*>(data.data()), data.size());

  uint8_t hash[32];
  sha256::finish(context, hash);
  return to_hex(hash, sizeof(hash));
}

}  // namespace


TEST_CASE("SHA-256 matches known vectors") {
  struct Vector {
    const char* name;
    std::string input;
    const char* expected;
  };

  const Vector vectors[] = {
      {"empty", "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
      {"abc", "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
      {"quick brown fox", "The quick brown fox jumps over the lazy dog",
       "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592"},
      {"56 bytes", std::string(56, 'a'),
       "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
      {"63 bytes", std::string(63, 'a'),
       "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
      {"64 bytes", std::string(64, 'a'),
       "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
      {"65 bytes", std::string(65, 'a'),
       "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
      {"119 bytes", std::string(119, 'a'),
       "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb"},
      {"120 bytes", std::string(120, 'a'),
       "2f3d335432c70b580af0e8e1b3674a7c020d683aa5f73aaaedfdc55af904c21c"},
      {"1000 bytes", std::string(1000, 'a'),
       "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"},
      {"million bytes", std::string(1000000, 'a'),
       "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"},
  };

  for (const Vector& vector : vectors) {
    INFO(vector.name);
    CHECK(sha256::hex(vector.input) == vector.expected);
  }
}


TEST_CASE("SHA-256 hex handles embedded null bytes") {
  const std::string input("abc\0def", 7);
  CHECK(sha256::hex(input) ==
        "516a5e926ce20c5f4d80f00e1a01abdf14986def6588d6abeed9fce090bc660c");
}


TEST_CASE("SHA-256 binary finish matches hex") {
  const std::string input = "The quick brown fox jumps over the lazy dog";
  CHECK(hash_bytes(input) == sha256::hex(input));
}


TEST_CASE("SHA-256 incremental updates match one-shot hashing") {
  std::string input;
  for (int i = 0; i < 200; ++i)
    input.push_back(static_cast<char>((i * 37 + 11) & 0xff));

  const std::string expected = sha256::hex(input);

  for (std::size_t chunk = 1; chunk <= 70; ++chunk) {
    sha256::Context context;
    sha256::init(context);

    for (std::size_t offset = 0; offset < input.size(); offset += chunk) {
      const std::size_t length =
          std::min(chunk, input.size() - offset);
      sha256::update(context,
                     reinterpret_cast<const uint8_t*>(input.data() + offset),
                     length);
    }

    uint8_t hash[32];
    sha256::finish(context, hash);
    INFO("chunk size = " << chunk);
    CHECK(to_hex(hash, sizeof(hash)) == expected);
  }
}


TEST_CASE("SHA-256 update accepts zero-length input") {
  sha256::Context context;
  sha256::init(context);
  sha256::update(context, nullptr, 0);

  uint8_t hash[32];
  sha256::finish(context, hash);
  CHECK(to_hex(hash, sizeof(hash)) == sha256::hex(""));
}


TEST_CASE("SHA-256 rotate right") {
  CHECK(sha256::rotr(0x12345678u, 8) == 0x78123456u);
  CHECK(sha256::rotr(0x00000001u, 1) == 0x80000000u);
  CHECK(sha256::rotr(0x80000000u, 1) == 0x40000000u);
}
