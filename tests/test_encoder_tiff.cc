// Unit tests for TIFFCompressor.
//
// Build and run with the Makefile in this directory:
//   make test_encoder_tiff
//   ./test_encoder_tiff
//   make check

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "TIFFCompressor.h"
#include "test_encoder_utils.h"

#include <tiffio.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct TiffReadMemory {
  const unsigned char* data;
  std::size_t size;
  std::size_t position;
};

extern "C" tsize_t tiff_read(thandle_t handle, tdata_t buffer, tsize_t count) {
  TiffReadMemory* memory = static_cast<TiffReadMemory*>(handle);
  if (memory->position >= memory->size) return 0;

  const std::size_t remaining = memory->size - memory->position;
  const std::size_t length =
      std::min(static_cast<std::size_t>(count), remaining);
  std::memcpy(buffer, memory->data + memory->position, length);
  memory->position += length;
  return static_cast<tsize_t>(length);
}

extern "C" tsize_t tiff_write(thandle_t, tdata_t, tsize_t) { return 0; }

extern "C" toff_t tiff_seek(thandle_t handle, toff_t offset, int whence) {
  TiffReadMemory* memory = static_cast<TiffReadMemory*>(handle);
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

  if (position > memory->size) return static_cast<toff_t>(-1);
  memory->position = static_cast<std::size_t>(position);
  return position;
}

extern "C" int tiff_close(thandle_t) { return 0; }

extern "C" toff_t tiff_size(thandle_t handle) {
  return static_cast<toff_t>(
      static_cast<TiffReadMemory*>(handle)->size);
}

extern "C" int tiff_map(thandle_t, tdata_t*, toff_t*) { return 0; }

extern "C" void tiff_unmap(thandle_t, tdata_t, toff_t) {}

struct TiffImage {
  unsigned int width;
  unsigned int height;
  int channels;
  int bit_depth;
  uint16_t sample_format;
  std::string software;
  std::vector<unsigned char> pixels;

  TiffImage()
      : width(0), height(0), channels(0), bit_depth(0),
        sample_format(SAMPLEFORMAT_UINT) {}
};

bool decode_tiff(const unsigned char* data, std::size_t size,
                 TiffImage& image) {
  TiffReadMemory memory;
  memory.data = data;
  memory.size = size;
  memory.position = 0;

  TIFF* tiff = TIFFClientOpen("memory", "r", static_cast<thandle_t>(&memory),
                              tiff_read, tiff_write, tiff_seek, tiff_close,
                              tiff_size, tiff_map, tiff_unmap);
  if (!tiff) return false;

  uint32_t width = 0;
  uint32_t height = 0;
  uint16_t channels = 0;
  uint16_t bits = 0;
  uint16_t planar = 0;
  uint16_t sample_format = SAMPLEFORMAT_UINT;

  if (!TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width) ||
      !TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height)) {
    TIFFClose(tiff);
    return false;
  }

  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &channels);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);

  const char* software = NULL;
  if (TIFFGetField(tiff, TIFFTAG_SOFTWARE, &software) && software)
    image.software = software;

  if (planar != PLANARCONFIG_CONTIG) {
    TIFFClose(tiff);
    return false;
  }

  const tmsize_t scanline_size = TIFFScanlineSize(tiff);
  if (scanline_size <= 0) {
    TIFFClose(tiff);
    return false;
  }

  image.width = width;
  image.height = height;
  image.channels = channels;
  image.bit_depth = bits;
  image.sample_format = sample_format;
  image.pixels.resize(static_cast<std::size_t>(scanline_size) * height);

  for (uint32_t row = 0; row < height; ++row) {
    unsigned char* scanline =
        &image.pixels[static_cast<std::size_t>(row) * scanline_size];
    if (TIFFReadScanline(tiff, scanline, row, 0) < 0) {
      TIFFClose(tiff);
      return false;
    }
  }

  TIFFClose(tiff);
  return true;
}

bool tiff_magic(const unsigned char* data) {
  return (data[0] == 'I' && data[1] == 'I') ||
         (data[0] == 'M' && data[1] == 'M');
}

// End of the first IFD.  A truncated final byte is detected when the CVT
// output is shorter than this offset.
std::size_t tiff_ifd_end(const unsigned char* data, std::size_t size) {
  REQUIRE(size >= 8);

  const bool little = data[0] == 'I' && data[1] == 'I';
  const bool big = data[0] == 'M' && data[1] == 'M';
  REQUIRE(little != big);

  const auto read16 = [little](const unsigned char* p) -> unsigned int {
    return little ? static_cast<unsigned int>(p[0]) |
                        (static_cast<unsigned int>(p[1]) << 8)
                  : (static_cast<unsigned int>(p[0]) << 8) |
                        static_cast<unsigned int>(p[1]);
  };
  const auto read32 = [little](const unsigned char* p) -> uint32_t {
    if (little) {
      return static_cast<uint32_t>(p[0]) |
             (static_cast<uint32_t>(p[1]) << 8) |
             (static_cast<uint32_t>(p[2]) << 16) |
             (static_cast<uint32_t>(p[3]) << 24);
    }
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
  };

  const uint32_t ifd_offset = read32(data + 4);
  REQUIRE(ifd_offset + 2 <= size);
  const unsigned int entries = read16(data + ifd_offset);
  return static_cast<std::size_t>(ifd_offset) + 2 + 12 * entries + 4;
}

void check_rgb_exact(const RawTile& source, const TiffImage& image) {
  CHECK(image.width == source.width);
  CHECK(image.height == source.height);
  CHECK(image.channels == source.channels);
  CHECK(image.bit_depth == source.bpc);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(std::memcmp(image.pixels.data(), source.data, source.dataLength) == 0);
}

void check_rgb16_exact(const RawTile& source, const TiffImage& image) {
  CHECK(image.width == source.width);
  CHECK(image.height == source.height);
  CHECK(image.channels == source.channels);
  CHECK(image.bit_depth == 16);
  REQUIRE(image.pixels.size() == source.dataLength);
  CHECK(test_encoder::count_different_16(
            static_cast<const unsigned short*>(source.data),
            reinterpret_cast<const unsigned short*>(image.pixels.data()),
            source.dataLength / 2) == 0);
}

// Decode a binary16 bit pattern (normal values only, as used in this test)
float half_to_float(uint16_t h) {
  const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
  const uint32_t exp = (h >> 10) & 0x1Fu;
  const uint32_t mant = h & 0x3FFu;
  const uint32_t bits = sign | (exp ? ((exp + 112u) << 23) : 0u) | (mant << 13);
  float v;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}


struct ExifMem {
  std::vector<unsigned char> data;
  toff_t position;
};

extern "C" tsize_t exif_mem_read(thandle_t handle, tdata_t buffer,
                                 tsize_t count) {
  ExifMem* memory = static_cast<ExifMem*>(handle);
  if (memory->position >= static_cast<toff_t>(memory->data.size())) return 0;
  const toff_t remaining =
      static_cast<toff_t>(memory->data.size()) - memory->position;
  const toff_t length = count < remaining ? count : remaining;
  std::memcpy(buffer, memory->data.data() + memory->position, length);
  memory->position += length;
  return static_cast<tsize_t>(length);
}

extern "C" tsize_t exif_mem_write(thandle_t handle, tdata_t buffer,
                                  tsize_t count) {
  ExifMem* memory = static_cast<ExifMem*>(handle);
  const std::size_t end = static_cast<std::size_t>(memory->position) + count;
  if (end > memory->data.size()) memory->data.resize(end);
  std::memcpy(memory->data.data() + memory->position, buffer, count);
  memory->position = static_cast<toff_t>(end);
  return count;
}

extern "C" toff_t exif_mem_seek(thandle_t handle, toff_t offset, int whence) {
  ExifMem* memory = static_cast<ExifMem*>(handle);
  switch (whence) {
    case SEEK_SET:
      memory->position = offset;
      break;
    case SEEK_CUR:
      memory->position += offset;
      break;
    case SEEK_END:
      memory->position =
          static_cast<toff_t>(memory->data.size()) + offset;
      break;
    default:
      return static_cast<toff_t>(-1);
  }
  return memory->position;
}

extern "C" int exif_mem_close(thandle_t) { return 0; }

extern "C" toff_t exif_mem_size(thandle_t handle) {
  return static_cast<toff_t>(static_cast<ExifMem*>(handle)->data.size());
}

extern "C" int exif_mem_map(thandle_t, tdata_t*, toff_t*) { return 0; }

extern "C" void exif_mem_unmap(thandle_t, tdata_t, toff_t) {}

// Write the EXIF tags used by the embedding tests into the current directory.
void set_exif_tags(TIFF* tif) {
  TIFFSetField(tif, EXIFTAG_EXPOSUREPROGRAM, 2);
  TIFFSetField(tif, EXIFTAG_FOCALLENGTH, 50.0f);
  TIFFSetField(tif, EXIFTAG_DATETIMEORIGINAL, "2024:01:15 10:30:00");
  TIFFSetField(tif, EXIFTAG_EXPOSURETIME, 1.0 / 125.0);
  TIFFSetField(tif, EXIFTAG_FNUMBER, 2.8f);
  TIFFSetField(tif, EXIFTAG_EXPOSUREBIASVALUE, -1.5f);
  TIFFSetField(tif, EXIFTAG_BRIGHTNESSVALUE, -2.75f);
  TIFFSetField(tif, EXIFTAG_TEMPERATURE, -10.5f);
  TIFFSetField(tif, EXIFTAG_SENSITIVITYTYPE, (uint16_t)1);
  TIFFSetField(tif, EXIFTAG_STANDARDOUTPUTSENSITIVITY, (uint32_t)100);
}

#ifdef HAVE_TIFF_GPS
// Write the GPS tags used by the embedding tests into the current directory.
void set_gps_tags(TIFF* tif) {
  const uint8_t version[4] = {2, 3, 0, 0};
  double latitude[3] = {54.0, 36.0, 12.5};
  double longitude[3] = {10.0, 30.0, 0.0};
  TIFFSetField(tif, GPSTAG_VERSIONID, version);
  TIFFSetField(tif, GPSTAG_LATITUDEREF, "N");
  TIFFSetField(tif, GPSTAG_LATITUDE, latitude);
  TIFFSetField(tif, GPSTAG_LONGITUDEREF, "E");
  TIFFSetField(tif, GPSTAG_LONGITUDE, longitude);
  TIFFSetField(tif, GPSTAG_ALTITUDEREF, (uint16_t)0);
  TIFFSetField(tif, GPSTAG_ALTITUDE, (double)34.5);
  TIFFSetField(tif, GPSTAG_STATUS, "A");
  TIFFSetField(tif, GPSTAG_DOP, (double)1.2);
}
#endif

// Patch the header's first-IFD offset, as EXIF.cc does during extraction.
// Classic TIFF stores a 4-byte offset at bytes 4-7, BigTIFF an 8-byte offset at
// bytes 8-15.
void patch_header_offset(unsigned char* bytes, bool bigtiff, uint64_t offset) {
  const bool little = bytes[0] == 'I' && bytes[1] == 'I';
  if (bigtiff) {
    for (int i = 0; i < 8; ++i) {
      const int shift = little ? 8 * i : 8 * (7 - i);
      bytes[8 + i] = static_cast<unsigned char>((offset >> shift) & 0xff);
    }
  } else {
    const uint32_t value = static_cast<uint32_t>(offset);
    if (little) {
      bytes[4] = value & 0xff;
      bytes[5] = (value >> 8) & 0xff;
      bytes[6] = (value >> 16) & 0xff;
      bytes[7] = (value >> 24) & 0xff;
    } else {
      bytes[4] = (value >> 24) & 0xff;
      bytes[5] = (value >> 16) & 0xff;
      bytes[6] = (value >> 8) & 0xff;
      bytes[7] = value & 0xff;
    }
  }
}

// Build a standalone EXIF TIFF blob (without the "Exif\0\0" prefix), the same
// form TPTImage produces for the "exif" metadata key: IFD0 references the EXIF
// and GPS sub-IFDs.
std::string build_exif_blob(bool bigtiff = false) {
  ExifMem memory;
  memory.position = 0;

  TIFF* tif =
      TIFFClientOpen("exif", bigtiff ? "w8" : "w", static_cast<thandle_t>(&memory),
                     exif_mem_read, exif_mem_write, exif_mem_seek,
                     exif_mem_close, exif_mem_size, exif_mem_map,
                     exif_mem_unmap);
  REQUIRE(tif != NULL);

  TIFFCreateEXIFDirectory(tif);
  set_exif_tags(tif);
  uint64_t exif_offset = 0;
  REQUIRE(TIFFWriteCustomDirectory(tif, &exif_offset) == 1);

#ifdef HAVE_TIFF_GPS
  TIFFFreeDirectory(tif);
  TIFFCreateGPSDirectory(tif);
  set_gps_tags(tif);
  uint64_t gps_offset = 0;
  REQUIRE(TIFFWriteCustomDirectory(tif, &gps_offset) == 1);
#endif

  TIFFFreeDirectory(tif);
  TIFFCreateDirectory(tif);
  TIFFSetField(tif, TIFFTAG_EXIFIFD, exif_offset);
#ifdef HAVE_TIFF_GPS
  TIFFSetField(tif, TIFFTAG_GPSIFD, gps_offset);
#endif

  uint64_t ifd0_offset = 0;
  REQUIRE(TIFFWriteCustomDirectory(tif, &ifd0_offset) == 1);
  TIFFFreeDirectory(tif);
  TIFFCreateDirectory(tif);
  TIFFClose(tif);

  REQUIRE(memory.data.size() >= (bigtiff ? 16u : 8u));
  std::string blob(reinterpret_cast<const char*>(memory.data.data()),
                   memory.data.size());
  patch_header_offset(reinterpret_cast<unsigned char*>(&blob[0]), bigtiff,
                      ifd0_offset);
  return blob;
}

// Build an EXIF stream where IFD0 contains TIFFTAG_EXIFIFD and TIFFTAG_GPSIFD,
// mirroring standard EXIF from JPEG APP1 markers.
std::string build_standard_jpeg_exif_blob(bool include_prefix = false,
                                          bool bigtiff = false) {
  ExifMem memory;
  memory.position = 0;

  TIFF* tif =
      TIFFClientOpen("exif", bigtiff ? "w8" : "w", static_cast<thandle_t>(&memory),
                     exif_mem_read, exif_mem_write, exif_mem_seek,
                     exif_mem_close, exif_mem_size, exif_mem_map,
                     exif_mem_unmap);
  REQUIRE(tif != NULL);

  TIFFCreateEXIFDirectory(tif);
  set_exif_tags(tif);
  uint64_t exif_offset = 0;
  REQUIRE(TIFFWriteCustomDirectory(tif, &exif_offset) == 1);

#ifdef HAVE_TIFF_GPS
  TIFFFreeDirectory(tif);
  TIFFCreateGPSDirectory(tif);
  set_gps_tags(tif);
  uint64_t gps_offset = 0;
  REQUIRE(TIFFWriteCustomDirectory(tif, &gps_offset) == 1);
#endif

  TIFFFreeDirectory(tif);
  TIFFCreateDirectory(tif);
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, 1);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, 1);
  TIFFSetField(tif, TIFFTAG_EXIFIFD, exif_offset);
#ifdef HAVE_TIFF_GPS
  TIFFSetField(tif, TIFFTAG_GPSIFD, gps_offset);
#endif

  uint64_t ifd0_offset = 0;
  REQUIRE(TIFFWriteCustomDirectory(tif, &ifd0_offset) == 1);
  TIFFFreeDirectory(tif);
  TIFFCreateDirectory(tif);
  TIFFClose(tif);

  std::vector<unsigned char> data = memory.data;
  patch_header_offset(data.data(), bigtiff, ifd0_offset);

  std::string result;
  if (include_prefix) {
    result.assign("Exif\0\0", 6);
  }
  result.append(reinterpret_cast<const char*>(data.data()), data.size());
  return result;
}

void check_embedded_exif(const unsigned char* data, std::size_t size) {
  TiffReadMemory memory;
  memory.data = data;
  memory.size = size;
  memory.position = 0;

  TIFF* tif = TIFFClientOpen("memory", "r", static_cast<thandle_t>(&memory),
                             tiff_read, tiff_write, tiff_seek, tiff_close,
                             tiff_size, tiff_map, tiff_unmap);
  REQUIRE(tif != NULL);

  uint64_t exif_offset = 0;
  REQUIRE(TIFFGetField(tif, TIFFTAG_EXIFIFD, &exif_offset));
  REQUIRE(exif_offset > 0);
#ifdef HAVE_TIFF_GPS
  uint64_t gps_offset = 0;
  REQUIRE(TIFFGetField(tif, TIFFTAG_GPSIFD, &gps_offset));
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

// Read the ICC profile and XMP packet written into the first directory.
bool read_tiff_metadata(const unsigned char* data, std::size_t size,
                        std::string& icc, std::string& xmp) {
  TiffReadMemory memory;
  memory.data = data;
  memory.size = size;
  memory.position = 0;

  TIFF* tif = TIFFClientOpen("memory", "r", static_cast<thandle_t>(&memory),
                             tiff_read, tiff_write, tiff_seek, tiff_close,
                             tiff_size, tiff_map, tiff_unmap);
  if (!tif) return false;

  uint32_t count = 0;
  void* value = NULL;
  if (TIFFGetField(tif, TIFFTAG_ICCPROFILE, &count, &value) &&
      value != NULL) {
    icc.assign(static_cast<const char*>(value), count);
  }

  count = 0;
  value = NULL;
  if (TIFFGetField(tif, TIFFTAG_XMLPACKET, &count, &value) && value != NULL) {
    xmp.assign(static_cast<const char*>(value), count);
  }

  TIFFClose(tif);
  return true;
}

}  // namespace


TEST_CASE("TIFF uncompressed RGB is lossless") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 1);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  const unsigned int length = test_encoder::one_shot(encoder, tile);

  REQUIRE(length > 0);
  CHECK(tile.compressionType == ImageEncoding::TIFF);
  CHECK(tile.dataLength == length);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(length >= 8);
  CHECK(tiff_magic(data));

  TiffImage image;
  REQUIRE(decode_tiff(data, length, image));
  check_rgb_exact(source, image);
}


TEST_CASE("TIFF LZW RGB is lossless") {
  if (!TIFFIsCODECConfigured(COMPRESSION_LZW)) {
    MESSAGE("LZW codec not configured");
    return;
  }

  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 2);
  RawTile source = tile;

  TIFFCompressor encoder(1, 0);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  check_rgb_exact(source, image);
}


TEST_CASE("TIFF Deflate RGB is lossless") {
  if (!TIFFIsCODECConfigured(COMPRESSION_ADOBE_DEFLATE)) {
    MESSAGE("Deflate codec not configured");
    return;
  }

  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 3);
  RawTile source = tile;

  TIFFCompressor encoder(2, 6);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  check_rgb_exact(source, image);
}


TEST_CASE("TIFF RGBA is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 8, 4);
  test_encoder::fill_alpha_gradient(tile, 4);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  check_rgb_exact(source, image);
}


TEST_CASE("TIFF 16-bit RGB is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 5);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  check_rgb16_exact(source, image);
}


TEST_CASE("TIFF 16-bit RGBA is lossless") {
  RawTile tile = test_encoder::make_tile(129, 130, 4, 16, 6);
  test_encoder::fill_alpha_gradient(tile, 6);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  check_rgb16_exact(source, image);
}


TEST_CASE("TIFF 16-bit Deflate RGB is lossless") {
  if (!TIFFIsCODECConfigured(COMPRESSION_ADOBE_DEFLATE)) {
    MESSAGE("Deflate codec not configured");
    return;
  }

  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 7);
  RawTile source = tile;

  TIFFCompressor encoder(2, 6);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  check_rgb16_exact(source, image);
}


TEST_CASE("TIFF 16-bit float RGB is lossless") {
  const unsigned int width = 129;
  const unsigned int height = 130;
  const unsigned int channels = 3;
  const std::size_t count = width * height * channels;

  RawTile tile(0, 0, 0, 0, width, height, channels, 32);
  tile.sampleType = SampleType::FLOATINGPOINT;
  tile.allocate();

  std::vector<float> source(count);
  float* pixels = static_cast<float*>(tile.data);
  for (std::size_t i = 0; i < count; ++i) {
    source[i] = static_cast<float>(i % 128) / 128.0f;
    pixels[i] = source[i];
  }
  tile.dataLength = static_cast<uint32_t>(count * sizeof(float));

  TIFFCompressor encoder(0, 0);
  encoder.setBitDepth(16);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  CHECK(image.width == width);
  CHECK(image.height == height);
  CHECK(image.channels == static_cast<int>(channels));
  CHECK(image.bit_depth == 16);
  CHECK(image.sample_format == SAMPLEFORMAT_IEEEFP);
  REQUIRE(image.pixels.size() == count * sizeof(uint16_t));

  const uint16_t* halves =
      reinterpret_cast<const uint16_t*>(image.pixels.data());
  for (std::size_t i = 0; i < count; ++i) {
    CHECK(std::fabs(half_to_float(halves[i]) - source[i]) < 1e-6f);
  }
}


TEST_CASE("TIFF 16-bit float CVT-style strips are readable and complete") {
  const unsigned int width = 257;
  const unsigned int height = 301;
  const unsigned int channels = 3;
  const std::size_t count = width * height * channels;

  RawTile tile(0, 0, 0, 0, width, height, channels, 32);
  tile.sampleType = SampleType::FLOATINGPOINT;
  tile.allocate();

  std::vector<float> source(count);
  float* pixels = static_cast<float*>(tile.data);
  for (std::size_t i = 0; i < count; ++i) {
    source[i] = static_cast<float>(i % 128) / 128.0f;
    pixels[i] = source[i];
  }
  tile.dataLength = static_cast<uint32_t>(count * sizeof(float));

  TIFFCompressor encoder(0, 0);
  encoder.setBitDepth(16);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t size = test_encoder::cvt_encode(
      encoder, tile, buffer.data(), buffer.size());

  TiffImage image;
  REQUIRE(decode_tiff(buffer.data(), size, image));
  CHECK(image.width == width);
  CHECK(image.height == height);
  CHECK(image.bit_depth == 16);
  CHECK(image.sample_format == SAMPLEFORMAT_IEEEFP);
  REQUIRE(image.pixels.size() == count * sizeof(uint16_t));

  const uint16_t* halves =
      reinterpret_cast<const uint16_t*>(image.pixels.data());
  for (std::size_t i = 0; i < count; ++i) {
    CHECK(std::fabs(half_to_float(halves[i]) - source[i]) < 1e-6f);
  }
}
TEST_CASE("TIFF 16-bit float overflow becomes infinity, not NaN") {
  const std::size_t count = 7;
  RawTile tile(0, 0, 0, 0, count, 1, 1, 32);
  tile.sampleType = SampleType::FLOATINGPOINT;
  tile.allocate();

  const float values[count] = {65536.0f, 65537.0f, -65537.0f, 1.0e30f,
                               INFINITY, -INFINITY, NAN};
  std::memcpy(tile.data, values, count * sizeof(float));
  tile.dataLength = static_cast<uint32_t>(count * sizeof(float));

  TIFFCompressor encoder(0, 0);
  encoder.setBitDepth(16);
  test_encoder::one_shot(encoder, tile);

  TiffImage image;
  REQUIRE(decode_tiff(static_cast<const unsigned char*>(tile.data),
                      tile.dataLength, image));
  REQUIRE(image.pixels.size() == count * sizeof(uint16_t));
  const uint16_t* halves =
      reinterpret_cast<const uint16_t*>(image.pixels.data());

  // Finite values >= 65536 overflow to +/-Infinity rather than quiet NaN
  CHECK(halves[0] == 0x7C00u);
  CHECK(halves[1] == 0x7C00u);
  CHECK(halves[2] == 0xFC00u);
  CHECK(halves[3] == 0x7C00u);
  // True Inf/NaN inputs pass through unchanged
  CHECK(halves[4] == 0x7C00u);
  CHECK(halves[5] == 0xFC00u);
  CHECK((halves[6] & 0x7C00u) == 0x7C00u);
  CHECK((halves[6] & 0x03FFu) != 0u);
}


TEST_CASE("TIFF CVT-style strips are readable and complete") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 8);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size > 0);
  CHECK(cvt_size >= tiff_ifd_end(buffer.data(), cvt_size));

  TiffImage image;
  REQUIRE(decode_tiff(buffer.data(), cvt_size, image));
  check_rgb_exact(source, image);
}


TEST_CASE("TIFF CVT-style narrow image is complete") {
  RawTile tile = test_encoder::make_uniform_tile(1, 1023, 3, 8, 128);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size > 0);
  CHECK(cvt_size >= tiff_ifd_end(buffer.data(), cvt_size));

  TiffImage image;
  REQUIRE(decode_tiff(buffer.data(), cvt_size, image));
  check_rgb_exact(source, image);
}


TEST_CASE("TIFF CompressStrip rejects a zero-height tile") {
  TIFFCompressor encoder(0, 0);
  unsigned char* output = NULL;
  CHECK_THROWS_WITH_AS(encoder.CompressStrip(NULL, &output, 1),
                       "TIFFCompressor :: Invalid zero-height tile",
                       std::string);
  CHECK(output == NULL);
}


TEST_CASE("TIFF CVT-style chunk boundary keeps the final byte") {
  // A height that is a multiple of the 128 pixel strip height, with a
  // compressed size that is not divisible by the strip count, makes the old
  // Finish() drop the last byte.  The image fits in a single TIFF strip, so
  // the one-shot and CVT outputs must be byte-identical.
  RawTile tile = test_encoder::make_edge_contrast_tile(3, 512, 3, 8, 128, 200);
  RawTile one = tile;
  RawTile source = tile;

  TIFFCompressor one_encoder(0, 0);
  test_encoder::one_shot(one_encoder, one);

  TIFFCompressor encoder(0, 0);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size == one.dataLength);
  CHECK(cvt_size >= tiff_ifd_end(buffer.data(), cvt_size));

  TiffImage image;
  REQUIRE(decode_tiff(buffer.data(), cvt_size, image));
  check_rgb_exact(source, image);

  // The final byte is the NUL terminator of the Software tag.  Without it
  // libtiff discards the tag and leaves software empty.
  REQUIRE(image.software.size() >= 7);
  CHECK(image.software.compare(0, 7, "iipsrv/") == 0);
}


TEST_CASE("TIFF 16-bit CVT-style strips are readable and complete") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 16, 9);
  RawTile source = tile;

  TIFFCompressor encoder(0, 0);
  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size > 0);
  CHECK(cvt_size >= tiff_ifd_end(buffer.data(), cvt_size));

  TiffImage image;
  REQUIRE(decode_tiff(buffer.data(), cvt_size, image));
  check_rgb16_exact(source, image);
}


TEST_CASE("TIFF embeds EXIF metadata") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 20);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_exif_blob());

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(tile.dataLength > 0);
  check_embedded_exif(data, tile.dataLength);
}

TEST_CASE("TIFF omits EXIF metadata when embedding is disabled") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 22);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_exif_blob());

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  test_encoder::one_shot(encoder, tile);

  TiffReadMemory memory;
  memory.data = static_cast<const unsigned char*>(tile.data);
  memory.size = tile.dataLength;
  memory.position = 0;

  TIFF* tif = TIFFClientOpen("memory", "r", static_cast<thandle_t>(&memory),
                             tiff_read, tiff_write, tiff_seek, tiff_close,
                             tiff_size, tiff_map, tiff_unmap);
  REQUIRE(tif != NULL);
  uint64_t exif_offset = 0;
  CHECK(!TIFFGetField(tif, TIFFTAG_EXIFIFD, &exif_offset));
#ifdef HAVE_TIFF_GPS
  uint64_t gps_offset = 0;
  CHECK(!TIFFGetField(tif, TIFFTAG_GPSIFD, &gps_offset));
#endif
  TIFFClose(tif);
}

TEST_CASE("TIFF CVT-style strips embed EXIF metadata") {
  RawTile tile = test_encoder::make_tile(257, 301, 3, 8, 23);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_exif_blob());

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedExifMetadata(true);

  std::vector<unsigned char> buffer(test_encoder::cvt_capacity(tile));
  const std::size_t cvt_size = test_encoder::cvt_encode(
      encoder, tile, buffer.data(), buffer.size());

  REQUIRE(cvt_size > 0);
  check_embedded_exif(buffer.data(), cvt_size);
}

TEST_CASE("TIFF embeds EXIF metadata from standard JPEG IFD0 stream") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 24);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_standard_jpeg_exif_blob(false));

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(tile.dataLength > 0);
  check_embedded_exif(data, tile.dataLength);
}

TEST_CASE("TIFF embeds EXIF metadata with Exif\\0\\0 prefix") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 25);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_standard_jpeg_exif_blob(true));

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(tile.dataLength > 0);
  check_embedded_exif(data, tile.dataLength);
}

TEST_CASE("TIFF embeds EXIF metadata from BigTIFF blob") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 26);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_exif_blob(true));

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(tile.dataLength > 0);
  check_embedded_exif(data, tile.dataLength);
}

TEST_CASE("TIFF embeds EXIF metadata from BigTIFF IFD0 stream") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 27);

  std::map<const std::string, const std::string> meta;
  meta.emplace("exif", build_standard_jpeg_exif_blob(false, true));

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedExifMetadata(true);
  test_encoder::one_shot(encoder, tile);

  const unsigned char* data = static_cast<const unsigned char*>(tile.data);
  REQUIRE(tile.dataLength > 0);
  check_embedded_exif(data, tile.dataLength);
}


TEST_CASE("TIFF embeds the ICC profile") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 30);

  std::map<const std::string, const std::string> meta;
  meta.emplace("icc", test_encoder::icc_profile());

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedICCProfile(true);
  test_encoder::one_shot(encoder, tile);

  std::string icc;
  std::string xmp;
  REQUIRE(read_tiff_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, icc, xmp));
  CHECK(icc == test_encoder::icc_profile());
}


TEST_CASE("TIFF embeds the XMP packet") {
  RawTile tile = test_encoder::make_tile(129, 130, 3, 8, 31);

  std::map<const std::string, const std::string> meta;
  meta.emplace("xmp", test_encoder::xmp_packet());

  TIFFCompressor encoder(0, 0);
  encoder.setMetadata(meta);
  encoder.embedXMPMetadata(true);
  test_encoder::one_shot(encoder, tile);

  std::string icc;
  std::string xmp;
  REQUIRE(read_tiff_metadata(static_cast<const unsigned char*>(tile.data),
                             tile.dataLength, icc, xmp));
  CHECK(xmp == test_encoder::xmp_packet());
}
