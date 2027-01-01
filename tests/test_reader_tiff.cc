// Tests for the Tiled Pyramidal TIFF reader (TPTImage).
//
// Fixtures are generated at run time; see test_reader_utils.h.

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "test_reader_utils.h"

#include "Logger.h"
#include "TPTImage.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <list>
#include <string>
#include <vector>

// Main.cc defines this global.  It is referenced by the reader logging paths,
// so provide it here when Main.o is not linked.
Logger logfile;

namespace {

struct PassthroughGuard {
  explicit PassthroughGuard(bool value)
      : previous_(IIPImage::codec_passthrough) {
    IIPImage::codec_passthrough = value;
  }

  ~PassthroughGuard() { IIPImage::codec_passthrough = previous_; }

 private:
  bool previous_;
};

bool has_comment_marker(const unsigned char* data, std::size_t length,
                        const char* text) {
  const std::size_t text_length = std::strlen(text);
  const std::size_t limit = std::min<std::size_t>(length, 128);

  for (std::size_t i = 0; i + 4 + text_length <= limit; ++i) {
    if (data[i] != 0xFF || data[i + 1] != 0xFE) continue;
    const std::size_t marker_length =
        (static_cast<std::size_t>(data[i + 2]) << 8) | data[i + 3];
    if (marker_length < 2 || i + 2 + marker_length > length) continue;
    if (std::memcmp(data + i + 4, text, text_length) == 0) return true;
  }

  return false;
}

struct ExifMemory {
  const unsigned char* data;
  std::size_t size;
  toff_t position;
};

extern "C" tsize_t exif_mem_read(thandle_t handle, tdata_t buffer,
                                 tsize_t count) {
  ExifMemory* memory = static_cast<ExifMemory*>(handle);
  if (memory->position >= static_cast<toff_t>(memory->size)) return 0;
  const toff_t remaining =
      static_cast<toff_t>(memory->size) - memory->position;
  const toff_t length = count < remaining ? count : remaining;
  std::memcpy(buffer, memory->data + memory->position, length);
  memory->position += length;
  return static_cast<tsize_t>(length);
}

extern "C" tsize_t exif_mem_write(thandle_t, tdata_t, tsize_t) { return 0; }

extern "C" toff_t exif_mem_seek(thandle_t handle, toff_t offset, int whence) {
  ExifMemory* memory = static_cast<ExifMemory*>(handle);
  toff_t position = memory->position;
  switch (whence) {
    case SEEK_SET:
      position = offset;
      break;
    case SEEK_CUR:
      position += offset;
      break;
    case SEEK_END:
      position = static_cast<toff_t>(memory->size) + offset;
      break;
    default:
      return static_cast<toff_t>(-1);
  }
  memory->position = position;
  return position;
}

extern "C" int exif_mem_close(thandle_t) { return 0; }

extern "C" toff_t exif_mem_size(thandle_t handle) {
  return static_cast<toff_t>(static_cast<ExifMemory*>(handle)->size);
}

extern "C" int exif_mem_map(thandle_t, tdata_t*, toff_t*) { return 0; }

extern "C" void exif_mem_unmap(thandle_t, tdata_t, toff_t) {}

// Locate the value of a classic TIFF IFD entry by tag, returning 0 if absent.
uint64_t find_ifd_entry(const unsigned char* data, std::size_t size,
                        uint64_t ifd_offset, uint16_t target_tag) {
  const bool little = data[0] == 'I' && data[1] == 'I';
  const auto read16 = [&](std::size_t p) -> uint16_t {
    return little ? static_cast<uint16_t>(data[p] | (data[p + 1] << 8))
                  : static_cast<uint16_t>((data[p] << 8) | data[p + 1]);
  };
  const auto read32 = [&](std::size_t p) -> uint32_t {
    if (little)
      return static_cast<uint32_t>(data[p]) |
             (static_cast<uint32_t>(data[p + 1]) << 8) |
             (static_cast<uint32_t>(data[p + 2]) << 16) |
             (static_cast<uint32_t>(data[p + 3]) << 24);
    return (static_cast<uint32_t>(data[p]) << 24) |
           (static_cast<uint32_t>(data[p + 1]) << 16) |
           (static_cast<uint32_t>(data[p + 2]) << 8) |
           static_cast<uint32_t>(data[p + 3]);
  };

  if (ifd_offset + 2 > size) return 0;
  const uint16_t count = read16(static_cast<std::size_t>(ifd_offset));
  if (ifd_offset + 2 + static_cast<uint64_t>(count) * 12 > size) return 0;
  for (uint16_t i = 0; i < count; ++i) {
    const std::size_t entry = static_cast<std::size_t>(ifd_offset) + 2 +
                              static_cast<std::size_t>(i) * 12;
    if (read16(entry) == target_tag) return read32(entry + 8);
  }
  return 0;
}

// Verify that an extracted EXIF blob is a classic TIFF whose IFD0 references
// the EXIF and GPS sub-IFDs written by test_reader::write_exif_tiff().
void check_exif_blob(const std::string& blob) {
  REQUIRE(blob.size() >= 8);

  const unsigned char* data =
      reinterpret_cast<const unsigned char*>(blob.data());
  const bool little = data[0] == 'I' && data[1] == 'I';
  const bool big = data[0] == 'M' && data[1] == 'M';
  REQUIRE(little != big);
  const bool magic_ok = (little && data[2] == 42 && data[3] == 0) ||
                        (big && data[2] == 0 && data[3] == 42);
  CHECK(magic_ok);

  uint32_t offset = 0;
  if (little) {
    offset = data[4] | (static_cast<uint32_t>(data[5]) << 8) |
             (static_cast<uint32_t>(data[6]) << 16) |
             (static_cast<uint32_t>(data[7]) << 24);
  } else {
    offset = (static_cast<uint32_t>(data[4]) << 24) |
             (static_cast<uint32_t>(data[5]) << 16) |
             (static_cast<uint32_t>(data[6]) << 8) | data[7];
  }
  REQUIRE(offset > 0);

  // The extracted blob is a classic TIFF whose IFD0 references the EXIF and GPS
  // sub-IFDs.  Open it in memory with header-only mode and resolve the pointers
  // from IFD0 (a regular TIFFOpen rejects IFD0 because it has no image fields).
  ExifMemory memory;
  memory.data = data;
  memory.size = blob.size();
  memory.position = 0;

  TIFF* tif = TIFFClientOpen("exif", "rhm", static_cast<thandle_t>(&memory),
                             exif_mem_read, exif_mem_write, exif_mem_seek,
                             exif_mem_close, exif_mem_size, exif_mem_map,
                             exif_mem_unmap);
  REQUIRE(tif != NULL);

  // Resolve the sub-IFD pointers directly from the IFD0 bytes: libtiff rejects
  // IFD0 because it has no image fields.
  const uint64_t exif_offset =
      find_ifd_entry(data, blob.size(), offset, 0x8769);
#ifdef HAVE_TIFF_GPS
  const uint64_t gps_offset =
      find_ifd_entry(data, blob.size(), offset, 0x8825);
#endif
  REQUIRE(exif_offset > 0);
#ifdef HAVE_TIFF_GPS
  REQUIRE(gps_offset > 0);
#endif
  REQUIRE(TIFFReadEXIFDirectory(tif, exif_offset) == 1);

  char* datetime = NULL;
  float exposure = 0.0f;
  float fnumber = 0.0f;
  uint16_t exposure_program = 0;
  float focal_length = 0.0f;

  REQUIRE(TIFFGetField(tif, EXIFTAG_EXPOSUREPROGRAM, &exposure_program));
  CHECK(exposure_program == 2);
  REQUIRE(TIFFGetField(tif, EXIFTAG_FOCALLENGTH, &focal_length));
  CHECK(std::abs(focal_length - 50.0f) < 1e-4);
  REQUIRE(TIFFGetField(tif, EXIFTAG_DATETIMEORIGINAL, &datetime));
  REQUIRE(datetime != NULL);
  CHECK(std::strcmp(datetime, "2024:01:15 10:30:00") == 0);
  REQUIRE(TIFFGetField(tif, EXIFTAG_EXPOSURETIME, &exposure));
  CHECK(std::abs(exposure - 1.0 / 125.0) < 1e-6);
  REQUIRE(TIFFGetField(tif, EXIFTAG_FNUMBER, &fnumber));
  CHECK(std::abs(fnumber - 2.8f) < 1e-4);

  float exp_bias = 0.0f;
  REQUIRE(TIFFGetField(tif, EXIFTAG_EXPOSUREBIASVALUE, &exp_bias));
  CHECK(std::abs(exp_bias - (-1.5f)) < 1e-4);

  float brightness = 0.0f;
  REQUIRE(TIFFGetField(tif, EXIFTAG_BRIGHTNESSVALUE, &brightness));
  CHECK(std::abs(brightness - (-2.75f)) < 1e-4);

  float temperature = 0.0f;
  REQUIRE(TIFFGetField(tif, EXIFTAG_TEMPERATURE, &temperature));
  CHECK(std::abs(temperature - (-10.5f)) < 1e-4);

  uint16_t sensitivity_type = 0;
  REQUIRE(TIFFGetField(tif, EXIFTAG_SENSITIVITYTYPE, &sensitivity_type));
  CHECK(sensitivity_type == 1);

  uint32_t standard_output_sensitivity = 0;
  REQUIRE(TIFFGetField(tif, EXIFTAG_STANDARDOUTPUTSENSITIVITY, &standard_output_sensitivity));
  CHECK(standard_output_sensitivity == 100);

#ifdef HAVE_TIFF_GPS
  // GPS sub-IFD
  REQUIRE(TIFFReadGPSDirectory(tif, gps_offset) == 1);

  uint8_t* version = NULL;
  char* latitude_ref = NULL;
  double* latitude = NULL;
  char* longitude_ref = NULL;
  double* longitude = NULL;
  uint16_t altitude_ref = 1;
  double altitude = 0.0;
  double dop = 0.0;

  REQUIRE(TIFFGetField(tif, GPSTAG_VERSIONID, &version));
  REQUIRE(version != NULL);
  CHECK(version[0] == 2);
  CHECK(version[1] == 3);
  CHECK(version[2] == 0);
  CHECK(version[3] == 0);
  REQUIRE(TIFFGetField(tif, GPSTAG_LATITUDEREF, &latitude_ref));
  REQUIRE(latitude_ref != NULL);
  CHECK(std::strcmp(latitude_ref, "N") == 0);
  REQUIRE(TIFFGetField(tif, GPSTAG_LATITUDE, &latitude));
  REQUIRE(latitude != NULL);
  CHECK(std::abs(latitude[0] - 54.0) < 1e-6);
  CHECK(std::abs(latitude[1] - 36.0) < 1e-6);
  CHECK(std::abs(latitude[2] - 12.5) < 1e-6);
  REQUIRE(TIFFGetField(tif, GPSTAG_LONGITUDEREF, &longitude_ref));
  REQUIRE(longitude_ref != NULL);
  CHECK(std::strcmp(longitude_ref, "E") == 0);
  REQUIRE(TIFFGetField(tif, GPSTAG_LONGITUDE, &longitude));
  REQUIRE(longitude != NULL);
  CHECK(std::abs(longitude[0] - 10.0) < 1e-6);
  CHECK(std::abs(longitude[1] - 30.0) < 1e-6);
  CHECK(std::abs(longitude[2] - 0.0) < 1e-6);
  REQUIRE(TIFFGetField(tif, GPSTAG_ALTITUDEREF, &altitude_ref));
  CHECK(altitude_ref == 0);
  REQUIRE(TIFFGetField(tif, GPSTAG_ALTITUDE, &altitude));
  CHECK(std::abs(altitude - 34.5) < 1e-6);
  REQUIRE(TIFFGetField(tif, GPSTAG_DOP, &dop));
  CHECK(std::abs(dop - 1.2) < 1e-6);
#endif

  TIFFClose(tif);
}

bool all_samples_equal(const RawTile& tile, unsigned char expected) {
  if (tile.data == NULL || tile.dataLength == 0) return false;
  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  return std::all_of(data, data + tile.dataLength,
                     [expected](unsigned char sample) {
                       return sample == expected;
                     });
}

void check_solid_tile(TPTImage& image, int x, unsigned int resolution,
                      unsigned int tile_number, unsigned int width,
                      unsigned int height, unsigned char expected) {
  RawTile tile =
      image.getTile(x, 90, resolution, 0, tile_number, ImageEncoding::RAW);
  CHECK(tile.hSequence == x);
  CHECK(tile.resolution == static_cast<int>(resolution));
  CHECK(tile.width == width);
  CHECK(tile.height == height);
  CHECK(tile.channels == 3);
  CHECK(tile.bpc == 8);
  REQUIRE(tile.data != NULL);
  CHECK(tile.dataLength == width * height * 3u);
  CHECK(all_samples_equal(tile, expected));
}

void check_pyramid_resolution_switching(const std::string& path) {
  TPTImage image(path);
  image.Initialise();
  image.openImage();

  REQUIRE(image.numResolutions == 3);
  REQUIRE(image.image_widths.size() == 3);
  REQUIRE(image.image_heights.size() == 3);
  CHECK(image.image_widths[0] == 128);
  CHECK(image.image_widths[1] == 64);
  CHECK(image.image_widths[2] == 32);
  CHECK(image.image_heights[0] == 96);
  CHECK(image.image_heights[1] == 48);
  CHECK(image.image_heights[2] == 24);

  // Revisit resolutions in both directions: directory selection must not rely
  // on the previously active IFD or SubIFD.
  const unsigned int resolutions[] = {0, 1, 2, 1, 0, 0, 2, 1, 2, 0};
  for (unsigned int resolution : resolutions) {
    const unsigned int native = image.numResolutions - 1 - resolution;
    const unsigned int expected_width = 128u >> native;
    const unsigned int expected_height = 96u >> native;
    const unsigned int expected_tile_width = std::min(32u, expected_width);
    const unsigned int expected_tile_height = std::min(32u, expected_height);

    RawTile tile =
        image.getTile(0, 90, resolution, 0, 0, ImageEncoding::RAW);
    CHECK(tile.resolution == static_cast<int>(resolution));
    CHECK(tile.width == expected_tile_width);
    CHECK(tile.height == expected_tile_height);
    CHECK(tile.channels == 3);
    CHECK(tile.bpc == 8);
    CHECK(tile.compressionType == ImageEncoding::RAW);
    REQUIRE(tile.data != NULL);
    CHECK(test_reader::count_mismatches_8(tile, 0, 0, expected_width,
                                          expected_height, 0) == 0);
  }
}

struct TileExpectation {
  unsigned int resolution;
  unsigned int tile_number;
  unsigned int x0;
  unsigned int y0;
  unsigned int width;
  unsigned int height;
  unsigned int image_width;
  unsigned int image_height;
};

void check_variable_tile_pyramid(const std::string& path) {
  TPTImage image(path);
  image.Initialise();
  image.openImage();

  REQUIRE(image.numResolutions == 3);
  REQUIRE(image.tile_widths.size() == 3);
  REQUIRE(image.tile_heights.size() == 3);
  CHECK(image.tile_widths[0] == 64);
  CHECK(image.tile_widths[1] == 32);
  CHECK(image.tile_widths[2] == 16);
  CHECK(image.tile_heights[0] == 32);
  CHECK(image.tile_heights[1] == 48);
  CHECK(image.tile_heights[2] == 16);

  const TileExpectation expected[] = {
      // Native levels are 200x150 (res 2), 100x75 (res 1), 50x37 (res 0).
      {0, 0, 0, 0, 16, 16, 50, 37},
      {0, 11, 48, 32, 2, 5, 50, 37},
      {2, 0, 0, 0, 64, 32, 200, 150},
      {2, 19, 192, 128, 8, 22, 200, 150},
      {1, 7, 96, 48, 4, 27, 100, 75},
      {0, 0, 0, 0, 16, 16, 50, 37},
      {2, 19, 192, 128, 8, 22, 200, 150},
      {1, 0, 0, 0, 32, 48, 100, 75},
      {0, 11, 48, 32, 2, 5, 50, 37},
  };

  for (const TileExpectation& e : expected) {
    RawTile tile = image.getTile(0, 90, e.resolution, 0, e.tile_number,
                                 ImageEncoding::RAW);
    CHECK(tile.resolution == static_cast<int>(e.resolution));
    CHECK(tile.width == e.width);
    CHECK(tile.height == e.height);
    REQUIRE(tile.data != NULL);
    CHECK(test_reader::count_mismatches_8(tile, e.x0, e.y0, e.image_width,
                                          e.image_height, 0) == 0);
  }
}

}  // namespace

TEST_CASE("TPTImage reads tiled pyramid metadata") {
  test_reader::TempDir dir;
  const std::string path = dir.file("pyramid.tif");
  test_reader::write_pyramid_tiff(path, 128, 96, 3, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();

  CHECK_FALSE(image.set());

  image.openImage();

  CHECK(image.set());
  CHECK(image.numResolutions == 3);
  CHECK(image.channels == 3);
  CHECK(image.bpc == 8);
  CHECK(image.sampleType == SampleType::FIXEDPOINT);
  CHECK(image.colorspace == ColorSpace::sRGB);
  CHECK(image.image_widths.size() == 3);
  CHECK(image.image_widths[0] == 128);
  CHECK(image.image_widths[1] == 64);
  CHECK(image.image_widths[2] == 32);
  CHECK(image.image_heights[0] == 96);
  CHECK(image.image_heights[1] == 48);
  CHECK(image.image_heights[2] == 24);
  CHECK(image.tile_widths[0] == 32);
  CHECK(image.tile_heights[0] == 32);
  CHECK(image.getTileWidth() == 32);
  CHECK(image.getTileHeight() == 32);
  CHECK(image.min.size() == 3);
  CHECK(image.min[0] == 0.0f);
  CHECK(image.max.size() == 3);
  CHECK(image.max[0] == 255.0f);
  CHECK(image.timestamp > 0);
}

TEST_CASE("TPTImage returns exact full resolution tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("pyramid.tif");
  test_reader::write_pyramid_tiff(path, 128, 96, 3, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  const unsigned int resolution = image.numResolutions - 1;
  const unsigned int tiles_x = 4;
  const unsigned int tiles_y = 3;

  for (unsigned int tile = 0; tile < tiles_x * tiles_y; ++tile) {
    const unsigned int tile_x = tile % tiles_x;
    const unsigned int tile_y = tile / tiles_x;

    RawTile raw = image.getTile(0, 90, resolution, 0, tile,
                                ImageEncoding::RAW);

    CHECK(raw.width == 32);
    CHECK(raw.height == 32);
    CHECK(raw.channels == 3);
    CHECK(raw.bpc == 8);
    CHECK(raw.compressionType == ImageEncoding::RAW);
    CHECK(raw.dataLength == 32u * 32u * 3u);
    CHECK(test_reader::count_mismatches_8(raw, tile_x * 32, tile_y * 32,
                                          128, 96, 0) == 0);
  }
}

TEST_CASE("TPTImage crops edge tiles to the image bounds") {
  test_reader::TempDir dir;
  const std::string path = dir.file("edge.tif");
  test_reader::write_pyramid_tiff(path, 100, 70, 1, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.numResolutions == 1);

  // 4x3 tiles: the last column is 4 pixels wide and the last row 6 high.
  RawTile right = image.getTile(0, 90, 0, 0, 3, ImageEncoding::RAW);
  CHECK(right.width == 4);
  CHECK(right.height == 32);
  CHECK(test_reader::count_mismatches_8(right, 96, 0, 100, 70, 0) == 0);

  RawTile bottom = image.getTile(0, 90, 0, 0, 8, ImageEncoding::RAW);
  CHECK(bottom.width == 32);
  CHECK(bottom.height == 6);
  CHECK(test_reader::count_mismatches_8(bottom, 0, 64, 100, 70, 0) == 0);

  RawTile corner = image.getTile(0, 90, 0, 0, 11, ImageEncoding::RAW);
  CHECK(corner.width == 4);
  CHECK(corner.height == 6);
  CHECK(test_reader::count_mismatches_8(corner, 96, 64, 100, 70, 0) == 0);
}

TEST_CASE("TPTImage handles non-square tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("nonsquare.tif");
  test_reader::write_pyramid_tiff(path, 200, 100, 1, 64, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.getTileWidth() == 64);
  CHECK(image.getTileHeight() == 32);

  RawTile first = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(first.width == 64);
  CHECK(first.height == 32);
  CHECK(test_reader::count_mismatches_8(first, 0, 0, 200, 100, 0) == 0);

  // 4x4 tiles: the final tile is 8x4.
  RawTile last = image.getTile(0, 90, 0, 0, 15, ImageEncoding::RAW);
  CHECK(last.width == 8);
  CHECK(last.height == 4);
  CHECK(test_reader::count_mismatches_8(last, 192, 96, 200, 100, 0) == 0);
}

TEST_CASE("TPTImage handles pyramids with different tile sizes per level") {
  test_reader::TempDir dir;
  const std::vector<unsigned int> tile_widths = {64, 32, 16};
  const std::vector<unsigned int> tile_heights = {32, 48, 16};

  const std::string classic_path = dir.file("variable_classic.tif");
  test_reader::write_variable_tile_pyramid_tiff(
      classic_path, 200, 150, tile_widths, tile_heights, 3, 8, false);
  check_variable_tile_pyramid(classic_path);

  const std::string subifd_path = dir.file("variable_subifd.tif");
  test_reader::write_variable_tile_pyramid_tiff(
      subifd_path, 200, 150, tile_widths, tile_heights, 3, 8, true);
  check_variable_tile_pyramid(subifd_path);
}

TEST_CASE("TPTImage returns exact lower resolution tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("pyramid.tif");
  test_reader::write_pyramid_tiff(path, 128, 96, 3, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  // Resolution 0 is the smallest level: 32x24 in a single tile.
  RawTile smallest = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  CHECK(smallest.width == 32);
  CHECK(smallest.height == 24);
  CHECK(test_reader::count_mismatches_8(smallest, 0, 0, 32, 24, 0) == 0);

  // Resolution 1 is 64x48 in a 2x2 tile grid.
  RawTile middle = image.getTile(0, 90, 1, 0, 0, ImageEncoding::RAW);
  CHECK(middle.width == 32);
  CHECK(middle.height == 32);
  CHECK(test_reader::count_mismatches_8(middle, 0, 0, 64, 48, 0) == 0);

  RawTile middle_bottom = image.getTile(0, 90, 1, 0, 3,
                                        ImageEncoding::RAW);
  CHECK(middle_bottom.width == 32);
  CHECK(middle_bottom.height == 16);
  CHECK(test_reader::count_mismatches_8(middle_bottom, 32, 32, 64, 48,
                                        0) == 0);
}

TEST_CASE("TPTImage switches resolutions on a classic TIFF pyramid") {
  test_reader::TempDir dir;
  const std::string path = dir.file("classic_switch.tif");
  test_reader::write_pyramid_tiff(path, 128, 96, 3, 32, 32, 3, 8, false);
  check_pyramid_resolution_switching(path);
}

TEST_CASE("TPTImage switches resolutions on a SubIFD TIFF pyramid") {
  test_reader::TempDir dir;
  const std::string path = dir.file("subifd_switch.tif");
  test_reader::write_pyramid_tiff(path, 128, 96, 3, 32, 32, 3, 8, true);
  check_pyramid_resolution_switching(path);
}

TEST_CASE("TPTImage reads image stacks with SubIFD pyramids") {
  test_reader::TempDir dir;
  const std::string path = dir.file("stack.tif");
  const std::vector<unsigned char> values = {41, 42, 173, 174};
  const std::vector<std::string> names = {"layer zero", "layer one"};
  const std::vector<double> scales = {1.0, 0.5};
  test_reader::write_stack_tiff(path, 96, 64, 2, 32, 32, 3, values, names,
                                scales);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.isStack());
  const std::list<Stack> stack = image.getStack();
  REQUIRE(stack.size() == 2u);
  std::list<Stack>::const_iterator it = stack.begin();
  CHECK(it->name == "layer zero");
  CHECK(std::abs(it->scale - 1.0f) < 1e-4f);
  ++it;
  CHECK(it->name == "layer one");
  CHECK(std::abs(it->scale - 0.5f) < 1e-4f);

  const std::list<int> horizontal = image.getHorizontalViewsList();
  REQUIRE(horizontal.size() == 2u);
  CHECK(horizontal.front() == 0);
  CHECK(horizontal.back() == 1);
  const std::list<int> vertical = image.getVerticalViewsList();
  REQUIRE(vertical.size() == 1u);
  CHECK(vertical.front() == 90);

  CHECK(image.numResolutions == 2);
  REQUIRE(image.image_widths.size() == 2u);
  REQUIRE(image.image_heights.size() == 2u);
  CHECK(image.image_widths[0] == 96);
  CHECK(image.image_widths[1] == 48);
  CHECK(image.image_heights[0] == 64);
  CHECK(image.image_heights[1] == 32);

  // Full resolution is 96x64 in 3x2 tiles; reduced is 48x32 in 2x1 tiles.
  check_solid_tile(image, 0, 1, 0, 32, 32, 41);
  check_solid_tile(image, 0, 1, 5, 32, 32, 41);
  check_solid_tile(image, 0, 0, 0, 32, 32, 42);
  check_solid_tile(image, 0, 0, 1, 16, 32, 42);
  check_solid_tile(image, 1, 1, 0, 32, 32, 173);
  check_solid_tile(image, 1, 1, 5, 32, 32, 173);
  check_solid_tile(image, 1, 0, 0, 32, 32, 174);
  check_solid_tile(image, 1, 0, 1, 16, 32, 174);
  // Switch back across both layers and resolutions.
  check_solid_tile(image, 0, 0, 1, 16, 32, 42);
  check_solid_tile(image, 0, 1, 0, 32, 32, 41);
  check_solid_tile(image, 1, 0, 1, 16, 32, 174);
  check_solid_tile(image, 1, 1, 5, 32, 32, 173);
}

#ifdef HAVE_GLOB_H
TEST_CASE("TPTImage reads image sequences with SubIFD pyramids") {
  test_reader::TempDir dir;
  const std::string path0 = dir.file("sequence_000_090.tif");
  const std::string path1 = dir.file("sequence_001_090.tif");
  test_reader::write_solid_pyramid_tiff(path0, 96, 64, 32, 32, 3, {41, 42});
  test_reader::write_solid_pyramid_tiff(path1, 128, 96, 32, 32, 3,
                                       {173, 174});

  TPTImage image(dir.path() + "/sequence_");
  image.Initialise();

  const std::list<int> horizontal = image.getHorizontalViewsList();
  REQUIRE(horizontal.size() == 2u);
  CHECK(horizontal.front() == 0);
  CHECK(horizontal.back() == 1);
  const std::list<int> vertical = image.getVerticalViewsList();
  REQUIRE(vertical.size() == 1u);
  CHECK(vertical.front() == 90);

  image.openImage();
  CHECK_FALSE(image.isStack());
  CHECK(image.numResolutions == 2);
  REQUIRE(image.image_widths.size() == 2u);
  CHECK(image.image_widths[0] == 96);
  CHECK(image.image_heights[0] == 64);

  check_solid_tile(image, 0, 1, 0, 32, 32, 41);
  check_solid_tile(image, 0, 0, 0, 32, 32, 42);
  check_solid_tile(image, 0, 0, 1, 16, 32, 42);
  check_solid_tile(image, 1, 1, 0, 32, 32, 173);
  CHECK(image.image_widths[0] == 128);
  CHECK(image.image_heights[0] == 96);
  check_solid_tile(image, 1, 0, 0, 32, 32, 174);
  check_solid_tile(image, 1, 0, 3, 32, 16, 174);
  // Switch back to the first file and its reduced level.
  check_solid_tile(image, 0, 0, 1, 16, 32, 42);
  CHECK(image.image_widths[0] == 96);
  CHECK(image.image_heights[0] == 64);
  check_solid_tile(image, 0, 1, 0, 32, 32, 41);
}
#endif

TEST_CASE("TPTImage rejects oversized tile sizes before allocation") {
  test_reader::TempDir dir;
  const std::string path = dir.file("oversized.tif");
  test_reader::write_oversized_tile_tiff(path, 65536);

  TPTImage image(path);
  image.Initialise();
  image.openImage();
  CHECK(image.getNumResolutions() == 1);

  bool threw = false;
  std::string message;
  try {
    image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
  }
  catch (const file_error& error) {
    threw = true;
    message = error.what();
  }
  CHECK(threw);
  CHECK(message.find("Tile byte size does not match image parameters") !=
        std::string::npos);
}

TEST_CASE("TPTImage rejects invalid resolutions and tiles") {
  test_reader::TempDir dir;
  const std::string path = dir.file("pyramid.tif");
  test_reader::write_pyramid_tiff(path, 64, 64, 1, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK_THROWS_AS(image.getTile(0, 90, image.numResolutions, 0, 0,
                                ImageEncoding::RAW),
                  file_error);
  CHECK_THROWS_AS(image.getTile(0, 90, 0, 0, 999, ImageEncoding::RAW),
                  file_error);
}

TEST_CASE("TPTImage rejects untiled TIFF") {
  test_reader::TempDir dir;
  const std::string path = dir.file("stripped.tif");
  test_reader::write_strip_tiff(path, 64, 64, 3, 8);

  TPTImage image(path);
  image.Initialise();

  CHECK_THROWS_AS(image.openImage(), file_error);
}

TEST_CASE("TPTImage rejects a malformed TIFF") {
  test_reader::TempDir dir;
  const std::string path = dir.file("malformed.tif");

  FILE* file = std::fopen(path.c_str(), "wb");
  REQUIRE(file != NULL);
  const char junk[] = "this is not a TIFF file";
  std::fwrite(junk, 1, sizeof(junk) - 1, file);
  std::fclose(file);

  // Register TPTImage's libtiff handlers so the log-only path is exercised
  TPTImage::setupLogging();

  TPTImage image(path);
  image.Initialise();

  bool threw = false;
  try {
    image.openImage();
  }
  catch (const file_error& error) {
    threw = true;
    CHECK(std::string(error.what()).find("TIFFOpen() failed") !=
          std::string::npos);
  }
  CHECK(threw);
  CHECK_FALSE(image.set());
}

TEST_CASE("TPTImage reads greyscale TIFF") {
  test_reader::TempDir dir;
  const std::string path = dir.file("grey.tif");
  test_reader::write_pyramid_tiff(path, 64, 48, 2, 32, 32, 1, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.channels == 1);
  CHECK(image.bpc == 8);
  CHECK(image.colorspace == ColorSpace::GREYSCALE);
  CHECK(image.min.size() == 1);
  CHECK(image.max.size() == 1);
  CHECK(image.max[0] == 255.0f);

  RawTile raw = image.getTile(0, 90, 1, 0, 0, ImageEncoding::RAW);
  CHECK(raw.channels == 1);
  CHECK(raw.width == 32);
  CHECK(raw.height == 32);
  CHECK(test_reader::count_mismatches_8(raw, 0, 0, 64, 48, 0) == 0);
}

TEST_CASE("TPTImage reads 16 bit TIFF") {
  test_reader::TempDir dir;
  const std::string path = dir.file("rgb16.tif");
  test_reader::write_pyramid_tiff(path, 64, 48, 2, 32, 32, 3, 16);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.channels == 3);
  CHECK(image.bpc == 16);
  CHECK(image.sampleType == SampleType::FIXEDPOINT);
  CHECK(image.max.size() == 3);
  CHECK(image.max[0] == 65535.0f);

  RawTile raw = image.getTile(0, 90, 1, 0, 0, ImageEncoding::RAW);
  CHECK(raw.bpc == 16);
  CHECK(raw.width == 32);
  CHECK(raw.height == 32);
  CHECK(test_reader::count_mismatches_16(raw, 0, 0, 64, 48, 0) == 0);
}

TEST_CASE("TPTImage JPEG passthrough uses the correct leading marker") {
  test_reader::TempDir dir;
  PassthroughGuard guard(true);

  SUBCASE("YCbCr JPEG-in-TIFF gets a JFIF marker") {
    const std::string path = dir.file("ycbcr.tif");
    test_reader::write_jpeg_tiff(path, 64, 64, 32, 32, true, 90);

    TPTImage image(path);
    image.Initialise();
    image.openImage();

    RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::JPEG);
    REQUIRE(raw.compressionType == ImageEncoding::JPEG);
    REQUIRE(raw.dataLength >= 4);

    const unsigned char* data =
        static_cast<const unsigned char*>(raw.data);
    CHECK(data[0] == 0xFF);
    CHECK(data[1] == 0xD8);
    CHECK(data[2] == 0xFF);
    CHECK(data[3] == 0xE0);
    REQUIRE(raw.dataLength >= 10);
    CHECK(std::memcmp(data + 6, "JFIF", 4) == 0);
    CHECK(has_comment_marker(data, raw.dataLength, "iipsrv/"));
    CHECK(data[raw.dataLength - 2] == 0xFF);
    CHECK(data[raw.dataLength - 1] == 0xD9);

    unsigned int width = 0;
    unsigned int height = 0;
    std::vector<unsigned char> rgb;
    REQUIRE_NOTHROW(
        rgb = test_reader::decode_jpeg(data, raw.dataLength, 3, width, height));
    REQUIRE(width == 32);
    REQUIRE(height == 32);
    CHECK(test_reader::count_mismatches_8(rgb.data(), width, height, 3, 0, 0,
                                          64, 64, 8) == 0);
  }

  SUBCASE("RGB JPEG-in-TIFF gets an Adobe APP14 marker") {
    const std::string path = dir.file("rgb.tif");
    test_reader::write_jpeg_tiff(path, 64, 64, 32, 32, false, 90);

    TPTImage image(path);
    image.Initialise();
    image.openImage();

    RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::JPEG);
    REQUIRE(raw.compressionType == ImageEncoding::JPEG);
    REQUIRE(raw.dataLength >= 4);

    const unsigned char* data =
        static_cast<const unsigned char*>(raw.data);
    CHECK(data[0] == 0xFF);
    CHECK(data[1] == 0xD8);
    CHECK(data[2] == 0xFF);
    CHECK(data[3] == 0xEE);
    REQUIRE(raw.dataLength >= 11);
    CHECK(std::memcmp(data + 6, "Adobe", 5) == 0);
    CHECK(has_comment_marker(data, raw.dataLength, "iipsrv/"));
    CHECK(data[raw.dataLength - 2] == 0xFF);
    CHECK(data[raw.dataLength - 1] == 0xD9);

    unsigned int width = 0;
    unsigned int height = 0;
    std::vector<unsigned char> rgb;
    REQUIRE_NOTHROW(
        rgb = test_reader::decode_jpeg(data, raw.dataLength, 3, width, height));
    REQUIRE(width == 32);
    REQUIRE(height == 32);
    CHECK(test_reader::count_mismatches_8(rgb.data(), width, height, 3, 0, 0,
                                          64, 64, 4) == 0);
  }
}

TEST_CASE("TPTImage honours the codec passthrough flag") {
  test_reader::TempDir dir;
  const std::string path = dir.file("ycbcr.tif");
  test_reader::write_jpeg_tiff(path, 64, 64, 32, 32, true, 90);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  {
    PassthroughGuard guard(true);

    RawTile jpeg = image.getTile(0, 90, 0, 0, 0, ImageEncoding::JPEG);
    CHECK(jpeg.compressionType == ImageEncoding::JPEG);

    RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
    CHECK(raw.compressionType == ImageEncoding::RAW);
    CHECK(raw.dataLength == 32u * 32u * 3u);
  }

  {
    PassthroughGuard guard(false);

    RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::JPEG);
    CHECK(raw.compressionType == ImageEncoding::RAW);
    CHECK(raw.dataLength == 32u * 32u * 3u);
    CHECK(test_reader::count_mismatches_8(raw, 0, 0, 64, 64, 8) == 0);
  }
}

TEST_CASE("TPTImage decodes cropped tiles instead of passing them through") {
  test_reader::TempDir dir;
  const std::string path = dir.file("edge_jpeg.tif");
  test_reader::write_jpeg_tiff(path, 100, 70, 32, 32, true, 100);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  PassthroughGuard guard(true);

  // Tile 11 is the bottom-right 4x6 tile and cannot be passed through because
  // it has to be cropped.
  RawTile raw = image.getTile(0, 90, 0, 0, 11, ImageEncoding::JPEG);
  CHECK(raw.compressionType == ImageEncoding::RAW);
  CHECK(raw.width == 4);
  CHECK(raw.height == 6);
  CHECK(test_reader::count_mismatches_8(raw, 96, 64, 100, 70, 8) == 0);
}

#if defined(HAVE_WEBP) && defined(COMPRESSION_WEBP)
TEST_CASE("TPTImage WebP passthrough and non-passthrough") {
  if (!test_reader::webp_tiff_supported()) return;

  test_reader::TempDir dir;
  const std::string path = dir.file("webp.tif");
  test_reader::write_webp_tiff(path, 64, 64, 32, 32, false, false);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  {
    PassthroughGuard guard(true);

    RawTile webp = image.getTile(0, 90, 0, 0, 0, ImageEncoding::WEBP);
    REQUIRE(webp.compressionType == ImageEncoding::WEBP);
    REQUIRE(webp.dataLength >= 12);

    const unsigned char* data =
        static_cast<const unsigned char*>(webp.data);
    CHECK(std::memcmp(data, "RIFF", 4) == 0);
    CHECK(std::memcmp(data + 8, "WEBP", 4) == 0);

    unsigned int width = 0;
    unsigned int height = 0;
    std::vector<unsigned char> rgb;
    REQUIRE_NOTHROW(
        rgb = test_reader::decode_webp(data, webp.dataLength, width, height));
    REQUIRE(width == 32);
    REQUIRE(height == 32);
    CHECK(test_reader::count_mismatches_8(rgb.data(), width, height, 3, 0, 0,
                                          64, 64, 16) == 0);

    RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::RAW);
    CHECK(raw.compressionType == ImageEncoding::RAW);
  }

  {
    PassthroughGuard guard(false);

    RawTile raw = image.getTile(0, 90, 0, 0, 0, ImageEncoding::WEBP);
    CHECK(raw.compressionType == ImageEncoding::RAW);
    CHECK(raw.dataLength == 32u * 32u * 3u);
    CHECK(test_reader::count_mismatches_8(raw, 0, 0, 64, 64, 16) == 0);
  }
}

TEST_CASE("TPTImage WebP passthrough handles tiles larger than the raw size") {
  if (!test_reader::webp_tiff_supported()) return;

  test_reader::TempDir dir;
  const std::string path = dir.file("webp_lossless_noise.tif");
  test_reader::write_webp_tiff(path, 64, 64, 32, 32, true, true);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  PassthroughGuard guard(true);

  RawTile webp = image.getTile(0, 90, 0, 0, 0, ImageEncoding::WEBP);
  REQUIRE(webp.compressionType == ImageEncoding::WEBP);

  // The lossless WebP stream is deliberately larger than the raw tile.
  CHECK(webp.dataLength > 32u * 32u * 3u);

  unsigned int width = 0;
  unsigned int height = 0;
  std::vector<unsigned char> rgb;
  REQUIRE_NOTHROW(
      rgb = test_reader::decode_webp(static_cast<const unsigned char*>(webp.data),
                                     webp.dataLength, width, height));
  REQUIRE(width == 32);
  REQUIRE(height == 32);
  CHECK(test_reader::count_mismatches_8(rgb.data(), width, height, 3, 0, 0,
                                        64, 64, 0, true) == 0);
}
#endif

TEST_CASE("TPTImage extracts EXIF metadata") {
  test_reader::TempDir dir;
  const std::string path = dir.file("exif.tif");
  test_reader::write_exif_tiff(path, 64, 64, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  check_exif_blob(image.getMetadata("exif"));
}

TEST_CASE("TPTImage extracts EXIF metadata from BigTIFF") {
  test_reader::TempDir dir;
  const std::string path = dir.file("exif-big.tif");
  test_reader::write_exif_tiff(path, 64, 64, 32, 32, 3, 8, "w8");

  TIFF* source = TIFFOpen(path.c_str(), "r");
  REQUIRE(source != NULL);
  CHECK(TIFFIsBigTIFF(source) == 1);
  TIFFClose(source);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  // Extraction always emits a classic TIFF blob, even from a BigTIFF source.
  check_exif_blob(image.getMetadata("exif"));
}

TEST_CASE("TPTImage reports no EXIF metadata when none is present") {
  test_reader::TempDir dir;
  const std::string path = dir.file("plain.tif");
  test_reader::write_pyramid_tiff(path, 64, 48, 1, 32, 32, 3, 8);

  TPTImage image(path);
  image.Initialise();
  image.openImage();

  CHECK(image.getMetadata("exif").empty());
}
