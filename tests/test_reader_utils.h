// Shared helpers for the image reader unit tests.
//
// Fixtures are generated at test time in a temporary directory with the same
// libraries the readers use (libtiff, libjpeg and, when available, OpenJPEG and
// libwebp).  Nothing is checked into the repository.

#ifndef IIPSRV_TEST_READER_UTILS_H
#define IIPSRV_TEST_READER_UTILS_H

#include "RawTile.h"

#include <tiffio.h>
#include <jpeglib.h>

#ifdef HAVE_WEBP
#include <webp/decode.h>
#endif

#ifdef HAVE_OPENJPEG
#include <openjpeg.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>

namespace test_reader {

// ---------------------------------------------------------------------------
// Temporary directory
// ---------------------------------------------------------------------------

// Return a normalized temporary directory, preferring TMPDIR when set
inline std::string temp_directory() {
  const char* tmpdir = std::getenv("TMPDIR");
  std::string dir = (tmpdir != NULL && tmpdir[0] != '\0') ? tmpdir : "/tmp";
  while (dir.size() > 1 && dir[dir.size() - 1] == '/')
    dir.erase(dir.size() - 1);
  return dir;
}

class TempDir {
 public:
  TempDir() {
    const std::string tmpl = temp_directory() + "/iipsrv-reader-XXXXXX";
    std::vector<char> buffer(tmpl.begin(), tmpl.end());
    buffer.push_back('\0');
    char* created = mkdtemp(buffer.data());
    if (!created) throw std::runtime_error("mkdtemp() failed");
    path_ = created;
  }

  ~TempDir() {
    for (std::size_t i = 0; i < files_.size(); ++i)
      std::remove(files_[i].c_str());
    rmdir(path_.c_str());
  }

  // Return a path inside the temporary directory and remember it for cleanup.
  std::string file(const std::string& name) {
    const std::string result = path_ + "/" + name;
    files_.push_back(result);
    return result;
  }

  const std::string& path() const { return path_; }

 private:
  std::string path_;
  std::vector<std::string> files_;
};

// ---------------------------------------------------------------------------
// Deterministic pixel patterns
// ---------------------------------------------------------------------------

// Smooth RGB/greyscale gradient.  Smooth data keeps JPEG block artefacts small
// enough for tight pixel comparisons.
inline unsigned char pattern_8(unsigned int x, unsigned int y, unsigned int c,
                               unsigned int w, unsigned int h) {
  if (c == 0)
    return static_cast<unsigned char>(w > 1 ? (x * 255u) / (w - 1) : 0);
  if (c == 1)
    return static_cast<unsigned char>(h > 1 ? (y * 255u) / (h - 1) : 0);
  return static_cast<unsigned char>(
      (w + h > 2) ? ((x + y) * 255u) / (w + h - 2) : 0);
}

inline unsigned short pattern_16(unsigned int x, unsigned int y, unsigned int c,
                                 unsigned int w, unsigned int h) {
  return static_cast<unsigned short>(pattern_8(x, y, c, w, h) * 257u);
}

// High entropy pattern used to force lossless WebP tiles to be larger than
// their raw size.
inline unsigned char pattern_noise_8(unsigned int x, unsigned int y,
                                     unsigned int c) {
  unsigned int v = (x * 1103515245u) ^ (y * 12345u) ^ (c * 2654435761u);
  v ^= v >> 13;
  v *= 0x5bd1e995u;
  v ^= v >> 15;
  return static_cast<unsigned char>(v >> 8);
}

// ---------------------------------------------------------------------------
// TIFF writers
// ---------------------------------------------------------------------------

inline void set_tiff_fields(TIFF* tif, unsigned int w, unsigned int h,
                            unsigned int tw, unsigned int th,
                            unsigned int channels, unsigned int bpc,
                            unsigned short compression,
                            unsigned short photometric) {
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, bpc);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, channels);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, photometric);
  TIFFSetField(tif, TIFFTAG_TILEWIDTH, tw);
  TIFFSetField(tif, TIFFTAG_TILELENGTH, th);
  TIFFSetField(tif, TIFFTAG_COMPRESSION, compression);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
}

inline void fill_tiff_tile(std::vector<unsigned char>& buffer,
                           unsigned int tw, unsigned int th,
                           unsigned int channels, unsigned int bpc,
                           unsigned int start_x, unsigned int start_y,
                           unsigned int image_w, unsigned int image_h,
                           bool noise) {
  std::fill(buffer.begin(), buffer.end(), 0);

  if (bpc == 16) {
    unsigned short* pixels =
        reinterpret_cast<unsigned short*>(buffer.data());
    for (unsigned int y = 0; y < th; ++y) {
      const unsigned int gy = start_y + y;
      if (gy >= image_h) break;
      for (unsigned int x = 0; x < tw; ++x) {
        const unsigned int gx = start_x + x;
        if (gx >= image_w) break;
        for (unsigned int c = 0; c < channels; ++c)
          pixels[(static_cast<std::size_t>(y) * tw + x) * channels + c] =
              pattern_16(gx, gy, c, image_w, image_h);
      }
    }
  } else {
    for (unsigned int y = 0; y < th; ++y) {
      const unsigned int gy = start_y + y;
      if (gy >= image_h) break;
      for (unsigned int x = 0; x < tw; ++x) {
        const unsigned int gx = start_x + x;
        if (gx >= image_w) break;
        for (unsigned int c = 0; c < channels; ++c)
          buffer[(static_cast<std::size_t>(y) * tw + x) * channels + c] =
              noise ? pattern_noise_8(gx, gy, c)
                    : pattern_8(gx, gy, c, image_w, image_h);
      }
    }
  }
}

inline void write_tiff_tiles(TIFF* tif, unsigned int w, unsigned int h,
                             unsigned int tw, unsigned int th,
                             unsigned int channels, unsigned int bpc,
                             bool noise = false) {
  const tsize_t tile_size = TIFFTileSize(tif);
  if (tile_size <= 0) throw std::runtime_error("TIFFTileSize() failed");

  std::vector<unsigned char> buffer(static_cast<std::size_t>(tile_size));
  const unsigned int tiles_x = (w + tw - 1) / tw;
  const unsigned int tiles_y = (h + th - 1) / th;

  for (unsigned int ty = 0; ty < tiles_y; ++ty) {
    for (unsigned int tx = 0; tx < tiles_x; ++tx) {
      fill_tiff_tile(buffer, tw, th, channels, bpc, tx * tw, ty * th, w, h,
                     noise);
      const tsize_t written = TIFFWriteEncodedTile(
          tif, ty * tiles_x + tx, buffer.data(), tile_size);
      if (written < 0)
        throw std::runtime_error("TIFFWriteEncodedTile() failed");
    }
  }
}

inline void set_subifd_tag(TIFF* tif, unsigned int levels) {
  if (levels <= 1) return;
  std::vector<toff_t> offsets(levels - 1, 0);
  if (!TIFFSetField(tif, TIFFTAG_SUBIFD,
                    static_cast<uint16_t>(levels - 1), offsets.data()))
    throw std::runtime_error("TIFFSetField(TIFFTAG_SUBIFD) failed");
}

inline void write_pyramid_tiff_impl(
    const std::string& path, unsigned int w, unsigned int h,
    const std::vector<unsigned int>& tile_widths,
    const std::vector<unsigned int>& tile_heights, unsigned int channels,
    unsigned int bpc, bool subifd) {
  const unsigned int levels = static_cast<unsigned int>(tile_widths.size());
  if (levels == 0 || tile_heights.size() != tile_widths.size())
    throw std::runtime_error("Invalid pyramid tile dimensions");

  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  for (unsigned int level = 0; level < levels; ++level) {
    const unsigned int lw = std::max(1u, w >> level);
    const unsigned int lh = std::max(1u, h >> level);
    const unsigned int tw = tile_widths[level];
    const unsigned int th = tile_heights[level];
    const unsigned short photometric =
        channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;

    if (level == 0 && subifd) set_subifd_tag(tif, levels);
    set_tiff_fields(tif, lw, lh, tw, th, channels, bpc, COMPRESSION_NONE,
                    photometric);
    if (subifd)
      TIFFSetField(tif, TIFFTAG_SUBFILETYPE,
                   level == 0 ? 0 : FILETYPE_REDUCEDIMAGE);
    write_tiff_tiles(tif, lw, lh, tw, th, channels, bpc);

    if (!TIFFWriteDirectory(tif)) {
      TIFFClose(tif);
      throw std::runtime_error("TIFFWriteDirectory() failed");
    }
  }

  TIFFClose(tif);
}

// Multi-IFD tiled pyramid: the full resolution is in IFD 0 and each subsequent
// IFD holds the next smaller level.  With subifd set, the reduced levels are
// stored in SubIFDs instead of successive top-level IFDs.
inline void write_pyramid_tiff(const std::string& path, unsigned int w,
                               unsigned int h, unsigned int levels,
                               unsigned int tw, unsigned int th,
                               unsigned int channels, unsigned int bpc,
                               bool subifd = false) {
  const std::vector<unsigned int> tile_widths(levels, tw);
  const std::vector<unsigned int> tile_heights(levels, th);
  write_pyramid_tiff_impl(path, w, h, tile_widths, tile_heights, channels, bpc,
                          subifd);
}

// Pyramid whose levels use different tile dimensions.
inline void write_variable_tile_pyramid_tiff(
    const std::string& path, unsigned int w, unsigned int h,
    const std::vector<unsigned int>& tile_widths,
    const std::vector<unsigned int>& tile_heights, unsigned int channels,
    unsigned int bpc, bool subifd = false) {
  write_pyramid_tiff_impl(path, w, h, tile_widths, tile_heights, channels, bpc,
                          subifd);
}

// Pyramid with explicit dimensions for each level.  The first entry is the
// full-resolution image; later entries model ceil-halved or otherwise
// non-standard stored pyramid levels.
inline void write_level_pyramid_tiff(
    const std::string& path, const std::vector<unsigned int>& widths,
    const std::vector<unsigned int>& heights, unsigned int tw,
    unsigned int th, unsigned int channels, unsigned int bpc,
    bool subifd = false) {
  const unsigned int levels = static_cast<unsigned int>(widths.size());
  if (levels == 0 || heights.size() != widths.size())
    throw std::runtime_error("Invalid pyramid level dimensions");

  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  for (unsigned int level = 0; level < levels; ++level) {
    const unsigned short photometric =
        channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;

    if (level == 0 && subifd) set_subifd_tag(tif, levels);
    set_tiff_fields(tif, widths[level], heights[level], tw, th, channels, bpc,
                    COMPRESSION_NONE, photometric);
    if (subifd)
      TIFFSetField(tif, TIFFTAG_SUBFILETYPE,
                   level == 0 ? 0 : FILETYPE_REDUCEDIMAGE);
    write_tiff_tiles(tif, widths[level], heights[level], tw, th, channels,
                     bpc);

    if (!TIFFWriteDirectory(tif)) {
      TIFFClose(tif);
      throw std::runtime_error("TIFFWriteDirectory() failed");
    }
  }

  TIFFClose(tif);
}

inline void write_solid_tiff_tiles(TIFF* tif, unsigned int w, unsigned int h,
                                   unsigned int tw, unsigned int th,
                                   unsigned int channels,
                                   unsigned char value) {
  const tsize_t tile_size = TIFFTileSize(tif);
  if (tile_size <= 0) throw std::runtime_error("TIFFTileSize() failed");

  std::vector<unsigned char> buffer(static_cast<std::size_t>(tile_size),
                                    value);
  const unsigned int tiles_x = (w + tw - 1) / tw;
  const unsigned int tiles_y = (h + th - 1) / th;

  for (unsigned int ty = 0; ty < tiles_y; ++ty) {
    for (unsigned int tx = 0; tx < tiles_x; ++tx) {
      const tsize_t written = TIFFWriteEncodedTile(
          tif, ty * tiles_x + tx, buffer.data(), tile_size);
      if (written < 0)
        throw std::runtime_error("TIFFWriteEncodedTile() failed");
    }
  }
}

// Pyramid whose pixels are a different solid value on each level.
inline void write_solid_pyramid_tiff(const std::string& path, unsigned int w,
                                     unsigned int h, unsigned int tw,
                                     unsigned int th, unsigned int channels,
                                     const std::vector<unsigned char>& values,
                                     bool subifd = true) {
  const unsigned int levels = static_cast<unsigned int>(values.size());
  if (levels == 0) throw std::runtime_error("Empty pyramid level values");

  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  for (unsigned int level = 0; level < levels; ++level) {
    const unsigned int lw = std::max(1u, w >> level);
    const unsigned int lh = std::max(1u, h >> level);
    const unsigned short photometric =
        channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;

    if (level == 0 && subifd) set_subifd_tag(tif, levels);
    set_tiff_fields(tif, lw, lh, tw, th, channels, 8, COMPRESSION_NONE,
                    photometric);
    if (subifd)
      TIFFSetField(tif, TIFFTAG_SUBFILETYPE,
                   level == 0 ? 0 : FILETYPE_REDUCEDIMAGE);
    write_solid_tiff_tiles(tif, lw, lh, tw, th, channels, values[level]);

    if (!TIFFWriteDirectory(tif)) {
      TIFFClose(tif);
      throw std::runtime_error("TIFFWriteDirectory() failed");
    }
  }

  TIFFClose(tif);
}

// Single-file image stack.  Each layer is a top-level FILETYPE_PAGE directory
// with a reduced-resolution SubIFD pyramid.  Values are indexed as
// values[layer * levels + level], where level 0 is the full resolution.
inline void write_stack_tiff(
    const std::string& path, unsigned int w, unsigned int h,
    unsigned int levels, unsigned int tw, unsigned int th,
    unsigned int channels, const std::vector<unsigned char>& values,
    const std::vector<std::string>& names,
    const std::vector<double>& scales) {
  const unsigned int layers = static_cast<unsigned int>(names.size());
  if (layers == 0 || levels == 0 || values.size() != layers * levels ||
      scales.size() != layers)
    throw std::runtime_error("Invalid stack fixture parameters");

  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  for (unsigned int layer = 0; layer < layers; ++layer) {
    const unsigned short photometric =
        channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;

    if (levels > 1) set_subifd_tag(tif, levels);
    set_tiff_fields(tif, w, h, tw, th, channels, 8, COMPRESSION_NONE,
                    photometric);
    TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_PAGE);
    if (!names[layer].empty())
      TIFFSetField(tif, TIFFTAG_DOCUMENTNAME, names[layer].c_str());
    TIFFSetField(tif, TIFFTAG_STONITS, scales[layer]);
    write_solid_tiff_tiles(tif, w, h, tw, th, channels,
                           values[layer * levels]);
    if (!TIFFWriteDirectory(tif)) {
      TIFFClose(tif);
      throw std::runtime_error("TIFFWriteDirectory() failed");
    }

    for (unsigned int level = 1; level < levels; ++level) {
      const unsigned int lw = std::max(1u, w >> level);
      const unsigned int lh = std::max(1u, h >> level);
      set_tiff_fields(tif, lw, lh, tw, th, channels, 8, COMPRESSION_NONE,
                      photometric);
      TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_REDUCEDIMAGE);
      write_solid_tiff_tiles(tif, lw, lh, tw, th, channels,
                             values[layer * levels + level]);
      if (!TIFFWriteDirectory(tif)) {
        TIFFClose(tif);
        throw std::runtime_error("TIFFWriteDirectory() failed");
      }
    }
  }

  TIFFClose(tif);
}

// Minimal classic TIFF declaring a single-channel tile larger than 4 GiB.
// Used to verify that oversized tile sizes are rejected before allocation.
inline void write_oversized_tile_tiff(const std::string& path,
                                      unsigned int tile_size) {
  std::vector<unsigned char> data;
  const auto put16 = [&data](uint16_t value) {
    data.push_back(static_cast<unsigned char>(value & 0xFF));
    data.push_back(static_cast<unsigned char>((value >> 8) & 0xFF));
  };
  const auto put32 = [&data](uint32_t value) {
    data.push_back(static_cast<unsigned char>(value & 0xFF));
    data.push_back(static_cast<unsigned char>((value >> 8) & 0xFF));
    data.push_back(static_cast<unsigned char>((value >> 16) & 0xFF));
    data.push_back(static_cast<unsigned char>((value >> 24) & 0xFF));
  };
  const auto entry_short = [&put16, &put32](uint16_t tag, uint16_t value) {
    put16(tag);
    put16(3);  // SHORT
    put32(1);
    put16(value);
    put16(0);
  };
  const auto entry_long = [&put16, &put32](uint16_t tag, uint32_t value) {
    put16(tag);
    put16(4);  // LONG
    put32(1);
    put32(value);
  };

  const uint16_t entry_count = 11;
  const uint32_t pixel_offset = 8 + 2 + entry_count * 12 + 4;

  put16(0x4949);  // Little-endian byte order
  put16(42);
  put32(8);
  put16(entry_count);
  entry_long(256, 16);            // ImageWidth
  entry_long(257, 16);            // ImageLength
  entry_short(258, 8);            // BitsPerSample
  entry_short(259, 1);            // Compression: none
  entry_short(262, 1);            // Photometric: min-is-black
  entry_short(277, 1);            // SamplesPerPixel
  entry_short(284, 1);            // PlanarConfiguration: contiguous
  entry_long(322, tile_size);     // TileWidth
  entry_long(323, tile_size);     // TileLength
  entry_long(324, pixel_offset);  // TileOffsets
  entry_long(325, 1);             // TileByteCounts
  put32(0);                       // Next IFD offset
  data.push_back(0);              // Placeholder tile byte

  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) throw std::runtime_error("fopen() write failed: " + path);
  const std::size_t written =
      std::fwrite(data.data(), 1, data.size(), file);
  std::fclose(file);
  if (written != data.size())
    throw std::runtime_error("fwrite() failed: " + path);
}

// Stripped (untiled) TIFF, used to check that TPTImage rejects it.
inline void write_strip_tiff(const std::string& path, unsigned int w,
                             unsigned int h, unsigned int channels,
                             unsigned int bpc) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, w);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, h);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, bpc);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, channels);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC,
               channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);
  TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_NONE);

  const std::size_t row_bytes =
      static_cast<std::size_t>(w) * channels * (bpc / 8);
  std::vector<unsigned char> row(row_bytes);

  for (unsigned int y = 0; y < h; ++y) {
    std::fill(row.begin(), row.end(), 0);
    if (bpc == 16) {
      unsigned short* pixels = reinterpret_cast<unsigned short*>(row.data());
      for (unsigned int x = 0; x < w; ++x)
        for (unsigned int c = 0; c < channels; ++c)
          pixels[static_cast<std::size_t>(x) * channels + c] =
              pattern_16(x, y, c, w, h);
    } else {
      for (unsigned int x = 0; x < w; ++x)
        for (unsigned int c = 0; c < channels; ++c)
          row[static_cast<std::size_t>(x) * channels + c] =
              pattern_8(x, y, c, w, h);
    }
    if (TIFFWriteScanline(tif, row.data(), y, 0) < 0)
      throw std::runtime_error("TIFFWriteScanline() failed");
  }

  TIFFClose(tif);
}

// Tiled TIFF carrying EXIF and GPS IFDs.  The custom directories are written
// first and the main image directory references them through TIFFTAG_EXIFIFD and
// TIFFTAG_GPSIFD, mirroring the way TIFFCompressor and EXIF.cc write the data.
inline void write_exif_tiff(const std::string& path, unsigned int w,
                            unsigned int h, unsigned int tw, unsigned int th,
                            unsigned int channels, unsigned int bpc,
                            const char* mode = "w") {
  TIFF* tif = TIFFOpen(path.c_str(), mode);
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  TIFFCreateEXIFDirectory(tif);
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

  uint64_t exif_offset = 0;
  if (TIFFWriteCustomDirectory(tif, &exif_offset) != 1) {
    TIFFClose(tif);
    throw std::runtime_error("TIFFWriteCustomDirectory() failed");
  }

#ifdef HAVE_TIFF_GPS
  TIFFCreateGPSDirectory(tif);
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

  uint64_t gps_offset = 0;
  if (TIFFWriteCustomDirectory(tif, &gps_offset) != 1) {
    TIFFClose(tif);
    throw std::runtime_error("TIFFWriteCustomDirectory() failed");
  }
#endif

  TIFFCreateDirectory(tif);
  TIFFSetField(tif, TIFFTAG_EXIFIFD, exif_offset);
#ifdef HAVE_TIFF_GPS
  TIFFSetField(tif, TIFFTAG_GPSIFD, gps_offset);
#endif

  const unsigned short photometric =
      channels == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB;
  set_tiff_fields(tif, w, h, tw, th, channels, bpc, COMPRESSION_NONE,
                  photometric);
  write_tiff_tiles(tif, w, h, tw, th, channels, bpc);

  TIFFClose(tif);
}

// JPEG-in-TIFF.  ycbcr selects PHOTOMETRIC_YCBCR (JFIF marker on passthrough)
// or PHOTOMETRIC_RGB (Adobe APP14 marker on passthrough).
inline void write_jpeg_tiff(const std::string& path, unsigned int w,
                            unsigned int h, unsigned int tw, unsigned int th,
                            bool ycbcr, int quality = 90) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  set_tiff_fields(tif, w, h, tw, th, 3, 8, COMPRESSION_JPEG,
                  ycbcr ? PHOTOMETRIC_YCBCR : PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_JPEGQUALITY, quality);
  TIFFSetField(tif, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB);
  if (ycbcr) TIFFSetField(tif, TIFFTAG_YCBCRSUBSAMPLING, 2, 2);

  write_tiff_tiles(tif, w, h, tw, th, 3, 8);
  TIFFClose(tif);
}

#ifdef COMPRESSION_WEBP
inline bool webp_tiff_supported() {
  return TIFFIsCODECConfigured(COMPRESSION_WEBP) != 0;
}

// WebP-in-TIFF.  lossless + noise produces tiles whose compressed size is
// larger than the raw tile size.
inline void write_webp_tiff(const std::string& path, unsigned int w,
                            unsigned int h, unsigned int tw, unsigned int th,
                            bool lossless, bool noise) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) throw std::runtime_error("TIFFOpen() write failed: " + path);

  set_tiff_fields(tif, w, h, tw, th, 3, 8, COMPRESSION_WEBP,
                  PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_WEBP_LEVEL, 90);
  if (lossless) TIFFSetField(tif, TIFFTAG_WEBP_LOSSLESS, 1);

  write_tiff_tiles(tif, w, h, tw, th, 3, 8, noise);
  TIFFClose(tif);
}
#endif

// ---------------------------------------------------------------------------
// Standalone JPEG and JPEG 2000 writers
// ---------------------------------------------------------------------------

inline void write_jpeg(const std::string& path, unsigned int w, unsigned int h,
                       unsigned int channels, int quality = 100,
                       unsigned int h_samp_factor = 1,
                       unsigned int v_samp_factor = 1,
                       bool progressive = false, bool noise = false) {
  FILE* file = std::fopen(path.c_str(), "wb");
  if (!file) throw std::runtime_error("fopen() write failed: " + path);

  jpeg_compress_struct cinfo;
  jpeg_error_mgr jerr;
  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_compress(&cinfo);
  jpeg_stdio_dest(&cinfo, file);

  cinfo.image_width = w;
  cinfo.image_height = h;
  cinfo.input_components = static_cast<int>(channels);
  cinfo.in_color_space = channels == 1 ? JCS_GRAYSCALE : JCS_RGB;

  jpeg_set_defaults(&cinfo);
  jpeg_set_quality(&cinfo, quality, TRUE);

  // Default 1x1 luma sampling gives 4:4:4, which keeps colour comparisons
  // tight.  Pass larger factors to exercise chroma subsampling.
  if (channels == 3) {
    cinfo.comp_info[0].h_samp_factor = static_cast<int>(h_samp_factor);
    cinfo.comp_info[0].v_samp_factor = static_cast<int>(v_samp_factor);
  }
  if (progressive) jpeg_simple_progression(&cinfo);

  jpeg_start_compress(&cinfo, TRUE);

  std::vector<unsigned char> row(static_cast<std::size_t>(w) * channels);
  while (cinfo.next_scanline < cinfo.image_height) {
    const unsigned int y = cinfo.next_scanline;
    for (unsigned int x = 0; x < w; ++x)
      for (unsigned int c = 0; c < channels; ++c)
        row[static_cast<std::size_t>(x) * channels + c] =
            noise ? pattern_noise_8(x, y, c)
                  : pattern_8(x, y, c, w, h);

    JSAMPROW row_pointer = row.data();
    jpeg_write_scanlines(&cinfo, &row_pointer, 1);
  }

  jpeg_finish_compress(&cinfo);
  jpeg_destroy_compress(&cinfo);
  std::fclose(file);
}

#ifdef HAVE_OPENJPEG
inline void write_jp2(const std::string& path, unsigned int w, unsigned int h,
                      unsigned int channels, unsigned int bpc,
                      unsigned int numres, bool lossless = true,
                      unsigned int chroma_subsampling = 1) {
  opj_image_cmptparm_t components[4];
  std::memset(components, 0, sizeof(components));
  for (unsigned int c = 0; c < channels; ++c) {
    // Luminance stays at full resolution; chroma can be subsampled
    const unsigned int dx = c == 0 ? 1 : chroma_subsampling;
    const unsigned int dy = c == 0 ? 1 : chroma_subsampling;
    components[c].dx = dx;
    components[c].dy = dy;
    components[c].w = (w + dx - 1) / dx;
    components[c].h = (h + dy - 1) / dy;
    components[c].prec = bpc;
    components[c].sgnd = 0;
  }

  const OPJ_COLOR_SPACE color_space =
      channels == 1 ? OPJ_CLRSPC_GRAY : OPJ_CLRSPC_SRGB;
  opj_image_t* image = opj_image_create(channels, components, color_space);
  if (!image) throw std::runtime_error("opj_image_create() failed");

  image->x0 = 0;
  image->y0 = 0;
  image->x1 = w;
  image->y1 = h;

  for (unsigned int c = 0; c < channels; ++c) {
    const unsigned int cw = components[c].w;
    const unsigned int ch = components[c].h;
    for (unsigned int y = 0; y < ch; ++y) {
      for (unsigned int x = 0; x < cw; ++x) {
        const std::size_t index = static_cast<std::size_t>(y) * cw + x;
        image->comps[c].data[index] =
            bpc == 16 ? pattern_16(x, y, c, cw, ch)
                      : pattern_8(x, y, c, cw, ch);
      }
    }
  }

  opj_cparameters_t parameters;
  opj_set_default_encoder_parameters(&parameters);
  parameters.tcp_numlayers = 1;
  parameters.cp_disto_alloc = 1;
  parameters.tcp_rates[0] = lossless ? 0.0f : 4.0f;
  parameters.numresolution = numres;
  parameters.irreversible = lossless ? 0 : 1;
  parameters.tcp_mct = channels == 3 ? 1 : 0;

  opj_codec_t* codec = opj_create_compress(OPJ_CODEC_JP2);
  if (!codec) {
    opj_image_destroy(image);
    throw std::runtime_error("opj_create_compress() failed");
  }

  if (!opj_setup_encoder(codec, &parameters, image)) {
    opj_destroy_codec(codec);
    opj_image_destroy(image);
    throw std::runtime_error("opj_setup_encoder() failed");
  }

  opj_stream_t* stream =
      opj_stream_create_default_file_stream(path.c_str(), false);
  if (!stream) {
    opj_destroy_codec(codec);
    opj_image_destroy(image);
    throw std::runtime_error("opj_stream_create_default_file_stream() failed");
  }

  if (!opj_start_compress(codec, image, stream) ||
      !opj_encode(codec, stream) || !opj_end_compress(codec, stream)) {
    opj_stream_destroy(stream);
    opj_destroy_codec(codec);
    opj_image_destroy(image);
    throw std::runtime_error("OpenJPEG encoding failed");
  }

  opj_stream_destroy(stream);
  opj_destroy_codec(codec);
  opj_image_destroy(image);
}
#endif

// ---------------------------------------------------------------------------
// Decoders used to validate passthrough streams
// ---------------------------------------------------------------------------

inline std::vector<unsigned char> decode_jpeg(const unsigned char* data,
                                              std::size_t size,
                                              unsigned int out_channels,
                                              unsigned int& w,
                                              unsigned int& h) {
  jpeg_decompress_struct cinfo;
  jpeg_error_mgr jerr;
  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_mem_src(&cinfo, data, static_cast<unsigned long>(size));

  if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
    jpeg_destroy_decompress(&cinfo);
    throw std::runtime_error("jpeg_read_header() failed");
  }

  cinfo.out_color_space = out_channels == 1 ? JCS_GRAYSCALE : JCS_RGB;
  jpeg_start_decompress(&cinfo);

  w = cinfo.output_width;
  h = cinfo.output_height;
  std::vector<unsigned char> output(
      static_cast<std::size_t>(w) * h * cinfo.output_components);

  while (cinfo.output_scanline < cinfo.output_height) {
    JSAMPROW row = output.data() +
                   static_cast<std::size_t>(cinfo.output_scanline) * w *
                       cinfo.output_components;
    jpeg_read_scanlines(&cinfo, &row, 1);
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  return output;
}

#ifdef HAVE_WEBP
inline std::vector<unsigned char> decode_webp(const unsigned char* data,
                                              std::size_t size,
                                              unsigned int& w,
                                              unsigned int& h) {
  int width = 0;
  int height = 0;
  if (!WebPGetInfo(data, size, &width, &height))
    throw std::runtime_error("WebPGetInfo() failed");

  w = static_cast<unsigned int>(width);
  h = static_cast<unsigned int>(height);
  std::vector<unsigned char> output(static_cast<std::size_t>(w) * h * 3);

  if (!WebPDecodeRGBInto(data, size, output.data(), output.size(), w * 3))
    throw std::runtime_error("WebPDecodeRGBInto() failed");

  return output;
}
#endif

// ---------------------------------------------------------------------------
// Pixel comparisons
// ---------------------------------------------------------------------------

inline std::size_t count_mismatches_8(const unsigned char* data,
                                      unsigned int w, unsigned int h,
                                      unsigned int channels,
                                      unsigned int x0, unsigned int y0,
                                      unsigned int image_w,
                                      unsigned int image_h,
                                      unsigned int tolerance,
                                      bool noise = false,
                                      unsigned int step = 1) {
  std::size_t mismatches = 0;
  for (unsigned int y = 0; y < h; ++y) {
    for (unsigned int x = 0; x < w; ++x) {
      for (unsigned int c = 0; c < channels; ++c) {
        const unsigned int expected =
            noise ? pattern_noise_8(x0 + x * step, y0 + y * step, c)
                  : pattern_8(x0 + x * step, y0 + y * step, c, image_w,
                              image_h);
        const unsigned int actual =
            data[(static_cast<std::size_t>(y) * w + x) * channels + c];
        const unsigned int difference =
            actual > expected ? actual - expected : expected - actual;
        if (difference > tolerance) ++mismatches;
      }
    }
  }
  return mismatches;
}

inline std::size_t count_mismatches_8(const RawTile& tile, unsigned int x0,
                                      unsigned int y0, unsigned int image_w,
                                      unsigned int image_h,
                                      unsigned int tolerance,
                                      bool noise = false,
                                      unsigned int step = 1) {
  return count_mismatches_8(
      static_cast<const unsigned char*>(tile.data), tile.width, tile.height,
      tile.channels, x0, y0, image_w, image_h, tolerance, noise, step);
}

inline std::size_t count_mismatches_16(const unsigned short* data,
                                       unsigned int w, unsigned int h,
                                       unsigned int channels,
                                       unsigned int x0, unsigned int y0,
                                       unsigned int image_w,
                                       unsigned int image_h,
                                       unsigned int tolerance) {
  std::size_t mismatches = 0;
  for (unsigned int y = 0; y < h; ++y) {
    for (unsigned int x = 0; x < w; ++x) {
      for (unsigned int c = 0; c < channels; ++c) {
        const unsigned int expected = pattern_16(x0 + x, y0 + y, c, image_w,
                                                 image_h);
        const unsigned int actual =
            data[(static_cast<std::size_t>(y) * w + x) * channels + c];
        const unsigned int difference =
            actual > expected ? actual - expected : expected - actual;
        if (difference > tolerance) ++mismatches;
      }
    }
  }
  return mismatches;
}

inline std::size_t count_mismatches_16(const RawTile& tile, unsigned int x0,
                                       unsigned int y0, unsigned int image_w,
                                       unsigned int image_h,
                                       unsigned int tolerance) {
  return count_mismatches_16(
      static_cast<const unsigned short*>(tile.data), tile.width, tile.height,
      tile.channels, x0, y0, image_w, image_h, tolerance);
}

}  // namespace test_reader

#endif
