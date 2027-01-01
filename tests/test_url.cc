// Unit tests for the URL decoder/filter utility.
//
// Build and run with the Makefile in this directory:
//   make test_url
//   ./test_url
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "URL.h"

#include <cstddef>
#include <string>

TEST_CASE("URL decodes plain text and plus signs") {
  CHECK(URL("").decode() == "");
  CHECK(URL("simple/path.tif").decode() == "simple/path.tif");
  CHECK(URL("a b").decode() == "a b");
  CHECK(URL("a+b").decode() == "a b");
  CHECK(URL("a%2Bb").decode() == "a+b");
}


TEST_CASE("URL decodes percent-encoded characters") {
  CHECK(URL("%20").decode() == " ");
  CHECK(URL("%2F").decode() == "/");
  CHECK(URL("%2f").decode() == "/");
  CHECK(URL("%41%42%43").decode() == "ABC");
  CHECK(URL("%30%39").decode() == "09");
  CHECK(URL("%25").decode() == "%");
  CHECK(URL("%2520").decode() == "%20");
  CHECK(URL("a%20b%2Fc").decode() == "a b/c");
}


TEST_CASE("URL decodes high bytes") {
  const std::string utf8 = URL("%C3%A9").decode();
  REQUIRE(utf8.size() == 2);
  CHECK(static_cast<unsigned char>(utf8[0]) == 0xC3);
  CHECK(static_cast<unsigned char>(utf8[1]) == 0xA9);

  const std::string high = URL("%FF").decode();
  REQUIRE(high.size() == 1);
  CHECK(static_cast<unsigned char>(high[0]) == 0xFF);
}


TEST_CASE("URL leaves malformed percent escapes untouched") {
  CHECK(URL("%").decode() == "%");
  CHECK(URL("%2").decode() == "%2");
  CHECK(URL("%zz").decode() == "%zz");
  CHECK(URL("%2G").decode() == "%2G");
  CHECK(URL("%G2").decode() == "%G2");
  CHECK(URL("100%").decode() == "100%");
  CHECK(URL("%%20").decode() == "% ");

  const std::string non_ascii = std::string("%") + "\xC3\xA9";
  CHECK(URL(non_ascii).decode() == non_ascii);
}


TEST_CASE("URL warns on malformed percent escapes") {
  URL truncated("%2");
  CHECK(truncated.decode() == "%2");
  CHECK(truncated.warning().find("Malformed") != std::string::npos);

  URL invalid("%zz");
  CHECK(invalid.decode() == "%zz");
  CHECK(invalid.warning().find("Malformed") != std::string::npos);
}


TEST_CASE("URL filters embedded NULL bytes") {
  URL url("a%00b");
  CHECK(url.decode() == "ab");
  CHECK(url.warning().find("embedded NULL") != std::string::npos);
  CHECK(url.warning().find("a%00b") != std::string::npos);

  CHECK(URL("%00").decode() == "");
  CHECK(URL("%000").decode() == "0");
  CHECK(URL("%0000").decode() == "00");
  CHECK(URL("%00%41").decode() == "A");
}


TEST_CASE("URL filters raw NULL bytes") {
  URL url(std::string("a\0b", 3));
  CHECK(url.decode() == "ab");
  CHECK(url.warning().find("raw NULL") != std::string::npos);
}


TEST_CASE("URL warning is empty for normal input") {
  URL url("plain%20path");
  CHECK(url.warning().empty());
  CHECK(url.decode() == "plain path");
  CHECK(url.warning().empty());
}


TEST_CASE("URL escapes JSON-sensitive characters") {
  CHECK(URL("plain").escape() == "plain");
  CHECK(URL("a%20b").escape() == "a b");
  CHECK(URL("a%25b").escape() == "a%b");
  CHECK(URL("a\\b").escape() == "a\\\\b");
  CHECK(URL("a\"b").escape() == "a\\\"b");
  CHECK(URL("a%0Ab").escape() == "a\\nb");
  CHECK(URL("a%09b").escape() == "a\\tb");
  CHECK(URL("a%01b").escape() == "a\\u0001b");
  CHECK(URL("a+b").escape() == "a b");
}


TEST_CASE("URL escape decodes and reports NULL filtering") {
  URL url("a%00b");
  CHECK(url.escape() == "ab");
  CHECK(url.warning().find("embedded NULL") != std::string::npos);
}


TEST_CASE("URL escape preserves single-encoded plus in IIIF id (issue 195)") {
  const std::string request_uri =
    "https://tafelmalerei.gnm.de/fcgi-bin/iipsrv.fcgi?IIIF=/srv/www/htdocs/"
    "sites/default/files/styles/wisski_pyramid/public/2018-07/"
    "Gm1161%252B1187_XR_WissKI.tif/info.json";
  const std::string suffix = "info.json";

  std::string id = request_uri;
  id.erase(id.length() - suffix.length() - 1, std::string::npos);

  URL json(id);
  std::string escapedFilename = json.escape();

  CHECK(escapedFilename ==
    "https://tafelmalerei.gnm.de/fcgi-bin/iipsrv.fcgi?IIIF=/srv/www/htdocs/"
    "sites/default/files/styles/wisski_pyramid/public/2018-07/"
    "Gm1161%2B1187_XR_WissKI.tif");
}


TEST_CASE("URL escape does not double percent-encode IIIF ids (issue 270)") {
  const std::string id =
    "https://maltalibraries.inforlib.uk/iguana/iiif/image/"
    "//10.76.136.69/DAMAssetsRW/5_16750_TIFF%2F6.tif";

  URL json(id);
  std::string escapedFilename = json.escape();

  CHECK(escapedFilename ==
    "https://maltalibraries.inforlib.uk/iguana/iiif/image/"
    "//10.76.136.69/DAMAssetsRW/5_16750_TIFF/6.tif");
  CHECK(escapedFilename.find("%%") == std::string::npos);
}


// The decode() "sanitize" flag removes the ./ and ../ path components and
// collapses repeated slashes.  These tests document the behaviour of
// URL::sanitize(), which is enabled for the FIF image path.


TEST_CASE("URL sanitize removes dot directory components") {
  CHECK(URL("./foo/bar").decode(true) == "foo/bar");
  CHECK(URL("a/./b").decode(true) == "a/b");
  CHECK(URL("./..").decode(true) == "");
  CHECK(URL("a/./").decode(true) == "a/");
}


TEST_CASE("URL sanitize removes ../ components") {
  CHECK(URL("../foo").decode(true) == "foo");
  CHECK(URL("../../foo").decode(true) == "foo");
  CHECK(URL("../../../etc/passwd").decode(true) == "etc/passwd");
  CHECK(URL("../../../../etc/passwd").decode(true) == "etc/passwd");
  CHECK(URL("a/../b").decode(true) == "a/b");
  CHECK(URL("a/b/../../../c").decode(true) == "a/b/c");
  CHECK(URL("/foo/../bar").decode(true) == "/foo/bar");
}


TEST_CASE("URL sanitize removes trailing ..") {
  CHECK(URL("foo/..").decode(true) == "foo");
  CHECK(URL("foo/bar/..").decode(true) == "foo/bar");
  CHECK(URL("../..").decode(true) == "");
  CHECK(URL("../../").decode(true) == "");
  CHECK(URL("foo/../..").decode(true) == "foo");
  CHECK(URL("a/./..").decode(true) == "a");
}


TEST_CASE("URL sanitize collapses repeated slashes") {
  CHECK(URL("foo//bar").decode(true) == "foo/bar");
  CHECK(URL("foo///bar").decode(true) == "foo/bar");
  CHECK(URL("a//./../b").decode(true) == "a/b");
  CHECK(URL("/foo//bar").decode(true) == "/foo/bar");
}


TEST_CASE("URL sanitize preserves legitimate dots in file names") {
  CHECK(URL("foo..bar").decode(true) == "foo..bar");
  CHECK(URL("foo/..bar").decode(true) == "foo/..bar");
  CHECK(URL(".hidden").decode(true) == ".hidden");
  CHECK(URL("..hidden").decode(true) == "..hidden");
  CHECK(URL("a..").decode(true) == "a..");
  CHECK(URL("a/..b").decode(true) == "a/..b");
}


TEST_CASE("URL sanitize handles percent-encoded traversal") {
  CHECK(URL("a/%2e%2e/b").decode(true) == "a/b");
  CHECK(URL("a/%2E%2E/b").decode(true) == "a/b");
  CHECK(URL("%2e%2e%2fetc%2fpasswd").decode(true) == "etc/passwd");
  CHECK(URL("a/%2e/b").decode(true) == "a/b");
  CHECK(URL("a/%2Eb").decode(true) == "a/.b");
  CHECK(URL("a/%2E%2Eb").decode(true) == "a/..b");
}


TEST_CASE("URL sanitize bounds path length") {
  std::string long_path(600, 'a');
  std::string sanitized = URL(long_path).decode(true);
  CHECK(sanitized.size() == 512);
  CHECK(sanitized == std::string(512, 'a'));
}


TEST_CASE("URL decode without sanitize is unchanged") {
  CHECK(URL("a/../b").decode() == "a/../b");
  CHECK(URL("./foo//bar").decode() == "./foo//bar");
  CHECK(URL("a/b/..").decode() == "a/b/..");
}
