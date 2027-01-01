// Shared helpers for the encoder unit tests.
//
// The encoded stream is assembled into a caller-provided unsigned char*
// buffer, mirroring the way CVT.cc writes the header, strips and Finish()
// output.  No std::vector is used for the encoded data.

#ifndef IIPSRV_TEST_ENCODER_UTILS_H
#define IIPSRV_TEST_ENCODER_UTILS_H

#include "Compressor.h"
#include "RawTile.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace test_encoder {

inline bool little_endian() {
  const unsigned short one = 1;
  return *reinterpret_cast<const unsigned char*>(&one) == 1;
}

inline unsigned int bytes_per_sample(const RawTile& tile) {
  return static_cast<unsigned int>(tile.bpc / 8);
}

inline std::size_t raw_size(const RawTile& tile) {
  return static_cast<std::size_t>(tile.width) * tile.height * tile.channels *
         bytes_per_sample(tile);
}

// Fill with a deterministic gradient plus 16x16 blocks.  Alpha channels are
// opaque by default so lossy codecs cannot discard the colour channels.
inline void fill_pattern(RawTile& tile, unsigned int seed = 1) {
  const unsigned int width = tile.width;
  const unsigned int height = tile.height;
  const int channels = tile.channels;

  if (tile.bpc == 16) {
    unsigned short* pixels = static_cast<unsigned short*>(tile.data);
    for (unsigned int y = 0; y < height; ++y) {
      for (unsigned int x = 0; x < width; ++x) {
        for (int c = 0; c < channels; ++c) {
          unsigned int value =
              (x * 257u + y * 131u + static_cast<unsigned int>(c) * 4099u +
               seed * 17u) &
              0xFFFFu;
          if (((x / 16u) + (y / 16u)) & 1u) value ^= 0x5555u;
          if ((channels == 2 || channels == 4) && c == channels - 1)
            value = 0xFFFFu;
          pixels[(static_cast<std::size_t>(y) * width + x) * channels + c] =
              static_cast<unsigned short>(value);
        }
      }
    }
  } else {
    unsigned char* pixels = static_cast<unsigned char*>(tile.data);
    for (unsigned int y = 0; y < height; ++y) {
      for (unsigned int x = 0; x < width; ++x) {
        for (int c = 0; c < channels; ++c) {
          unsigned int value =
              (x * 3u + y * 5u + static_cast<unsigned int>(c) * 37u +
               seed * 13u) &
              0xFFu;
          if (((x / 16u) + (y / 16u)) & 1u) value ^= 0x55u;
          if ((channels == 2 || channels == 4) && c == channels - 1)
            value = 0xFFu;
          pixels[(static_cast<std::size_t>(y) * width + x) * channels + c] =
              static_cast<unsigned char>(value);
        }
      }
    }
  }
}

// Replace the alpha channel with a gradient (useful for lossless formats).
inline void fill_alpha_gradient(RawTile& tile, unsigned int seed = 1) {
  if (tile.channels != 2 && tile.channels != 4) return;

  const unsigned int width = tile.width;
  const unsigned int height = tile.height;
  const int channels = tile.channels;
  const int alpha = channels - 1;

  if (tile.bpc == 16) {
    unsigned short* pixels = static_cast<unsigned short*>(tile.data);
    for (unsigned int y = 0; y < height; ++y) {
      for (unsigned int x = 0; x < width; ++x) {
        pixels[(static_cast<std::size_t>(y) * width + x) * channels + alpha] =
            static_cast<unsigned short>(
                1u + ((x * 257u + y * 131u + seed * 17u) % 65535u));
      }
    }
  } else {
    unsigned char* pixels = static_cast<unsigned char*>(tile.data);
    for (unsigned int y = 0; y < height; ++y) {
      for (unsigned int x = 0; x < width; ++x) {
        pixels[(static_cast<std::size_t>(y) * width + x) * channels + alpha] =
            static_cast<unsigned char>(
                1u + ((x * 3u + y * 5u + seed * 13u) % 255u));
      }
    }
  }
}

inline RawTile make_tile(unsigned int width, unsigned int height, int channels,
                         int bpc = 8, unsigned int seed = 1) {
  RawTile tile(0, 0, 0, 0, static_cast<int>(width),
               static_cast<int>(height), channels, bpc);
  tile.allocate();
  fill_pattern(tile, seed);
  tile.dataLength = static_cast<uint32_t>(raw_size(tile));
  return tile;
}

inline RawTile make_uniform_tile(unsigned int width, unsigned int height,
                                 int channels, int bpc, unsigned int value) {
  RawTile tile(0, 0, 0, 0, static_cast<int>(width),
               static_cast<int>(height), channels, bpc);
  tile.allocate();

  if (bpc == 16) {
    unsigned short* pixels = static_cast<unsigned short*>(tile.data);
    const std::size_t count = raw_size(tile) / 2;
    for (std::size_t i = 0; i < count; ++i)
      pixels[i] = static_cast<unsigned short>(value);
  } else {
    std::memset(tile.data, static_cast<int>(value & 0xFFu), raw_size(tile));
  }

  tile.dataLength = static_cast<uint32_t>(raw_size(tile));
  return tile;
}

// A uniform tile whose first and last pixel differ from the background.  The
// resulting compressed stream is not a multiple of the strip count, so the
// final chunk boundary lands on or before the last byte.  This is the case
// that exposes a one byte truncation in Finish().
inline RawTile make_edge_contrast_tile(unsigned int width, unsigned int height,
                                       int channels, int bpc,
                                       unsigned int background,
                                       unsigned int edge) {
  RawTile tile =
      make_uniform_tile(width, height, channels, bpc, background);

  if (bpc == 16) {
    unsigned short* pixels = static_cast<unsigned short*>(tile.data);
    pixels[0] = static_cast<unsigned short>(edge);
    pixels[raw_size(tile) / 2 - channels] =
        static_cast<unsigned short>(edge);
  } else {
    unsigned char* pixels = static_cast<unsigned char*>(tile.data);
    pixels[0] = static_cast<unsigned char>(edge);
    pixels[raw_size(tile) - channels] = static_cast<unsigned char>(edge);
  }

  return tile;
}

// Enough room for the header, every strip and the Finish() output.  The
// per-strip allowance matches CVT.cc's width*channels*strip_height+65536.
inline std::size_t cvt_capacity(const RawTile& tile,
                                unsigned int strip_height = 128) {
  const std::size_t row_bytes =
      static_cast<std::size_t>(tile.width) * tile.channels *
      bytes_per_sample(tile);
  const std::size_t strips =
      (static_cast<std::size_t>(tile.height) + strip_height - 1) /
      strip_height;
  const std::size_t strip_capacity = row_bytes * strip_height + 65536;
  return 65536 + strips * strip_capacity + 65536;
}

inline unsigned int one_shot(Compressor& encoder, RawTile& tile) {
  return encoder.Compress(tile);
}

// Mirror CVT.cc: InitCompression(full image), then one CompressStrip() per
// strip, then Finish().  The header is copied before the first strip because
// the JPEG and PNG compressors delete it in CompressStrip().
inline std::size_t cvt_encode(Compressor& encoder, RawTile& tile,
                              unsigned char* output,
                              std::size_t output_capacity,
                              unsigned int strip_height = 128) {
  encoder.InitCompression(tile, tile.height);

  std::size_t total = 0;
  const unsigned int header_size = encoder.getHeaderSize();
  if (header_size > 0) {
    if (total + header_size > output_capacity)
      throw std::runtime_error("cvt_encode: header does not fit");
    std::memcpy(output + total, encoder.getHeader(), header_size);
    total += header_size;
  }

  const std::size_t row_bytes =
      static_cast<std::size_t>(tile.width) * tile.channels *
      bytes_per_sample(tile);
  const unsigned int strips =
      (tile.height + strip_height - 1) / strip_height;

  unsigned char* strip_output = NULL;
  for (unsigned int n = 0; n < strips; ++n) {
    const unsigned int height =
        std::min(strip_height, tile.height - n * strip_height);
    unsigned char* input =
        static_cast<unsigned char*>(tile.data) +
        static_cast<std::size_t>(n) * strip_height * row_bytes;
    const unsigned int length =
        encoder.CompressStrip(input, &strip_output, height);
    if (total + length > output_capacity)
      throw std::runtime_error("cvt_encode: strip does not fit");
    if (length > 0) {
      std::memcpy(output + total, strip_output, length);
      total += length;
    }
  }

  const unsigned int length = encoder.Finish(&strip_output);
  if (total + length > output_capacity)
    throw std::runtime_error("cvt_encode: finish does not fit");
  if (length > 0) {
    std::memcpy(output + total, strip_output, length);
    total += length;
  }

  return total;
}

inline std::size_t count_different_8(const unsigned char* a,
                                     const unsigned char* b, std::size_t n,
                                     unsigned int tolerance = 0) {
  std::size_t different = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned int av = a[i];
    const unsigned int bv = b[i];
    const unsigned int diff = av > bv ? av - bv : bv - av;
    if (diff > tolerance) ++different;
  }
  return different;
}

inline double mean_abs_diff_8(const unsigned char* a, const unsigned char* b,
                              std::size_t n) {
  if (n == 0) return 0.0;
  double sum = 0.0;
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned int av = a[i];
    const unsigned int bv = b[i];
    sum += av > bv ? av - bv : bv - av;
  }
  return sum / static_cast<double>(n);
}

inline std::size_t count_different_16(const unsigned short* a,
                                      const unsigned short* b, std::size_t n,
                                      unsigned int tolerance = 0) {
  std::size_t different = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const unsigned int av = a[i];
    const unsigned int bv = b[i];
    const unsigned int diff = av > bv ? av - bv : bv - av;
    if (diff > tolerance) ++different;
  }
  return different;
}

inline std::vector<unsigned char> triplicate_gray_8(const RawTile& tile) {
  const std::size_t pixels =
      static_cast<std::size_t>(tile.width) * tile.height;
  const unsigned char* source = static_cast<const unsigned char*>(tile.data);
  std::vector<unsigned char> result(pixels * 3);
  for (std::size_t i = 0; i < pixels; ++i) {
    result[i * 3 + 0] = source[i];
    result[i * 3 + 1] = source[i];
    result[i * 3 + 2] = source[i];
  }
  return result;
}

// A small but complete RGB ICC v4 profile.  PNG and JPEG XL validate ICC
// profiles, so the metadata tests must use a real profile rather than
// arbitrary bytes.  The profile was generated with lcms2 from the sRGB
// primaries and a 2.2 gamma curve.
inline const std::string& icc_profile() {
  static const unsigned char bytes[] = {
      0x00, 0x00, 0x02, 0x38, 0x6c, 0x63, 0x6d, 0x73, 0x04, 0x40, 0x00, 0x00,
      0x6d, 0x6e, 0x74, 0x72, 0x52, 0x47, 0x42, 0x20, 0x58, 0x59, 0x5a, 0x20,
      0x07, 0xea, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x0b, 0x00, 0x09, 0x00, 0x1a,
      0x61, 0x63, 0x73, 0x70, 0x41, 0x50, 0x50, 0x4c, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf6, 0xd6,
      0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xd3, 0x2d, 0x6c, 0x63, 0x6d, 0x73,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b,
      0x64, 0x65, 0x73, 0x63, 0x00, 0x00, 0x01, 0x08, 0x00, 0x00, 0x00, 0x34,
      0x63, 0x70, 0x72, 0x74, 0x00, 0x00, 0x01, 0x3c, 0x00, 0x00, 0x00, 0x4c,
      0x77, 0x74, 0x70, 0x74, 0x00, 0x00, 0x01, 0x88, 0x00, 0x00, 0x00, 0x14,
      0x63, 0x68, 0x61, 0x64, 0x00, 0x00, 0x01, 0x9c, 0x00, 0x00, 0x00, 0x2c,
      0x72, 0x58, 0x59, 0x5a, 0x00, 0x00, 0x01, 0xc8, 0x00, 0x00, 0x00, 0x14,
      0x62, 0x58, 0x59, 0x5a, 0x00, 0x00, 0x01, 0xdc, 0x00, 0x00, 0x00, 0x14,
      0x67, 0x58, 0x59, 0x5a, 0x00, 0x00, 0x01, 0xf0, 0x00, 0x00, 0x00, 0x14,
      0x72, 0x54, 0x52, 0x43, 0x00, 0x00, 0x02, 0x04, 0x00, 0x00, 0x00, 0x10,
      0x67, 0x54, 0x52, 0x43, 0x00, 0x00, 0x02, 0x04, 0x00, 0x00, 0x00, 0x10,
      0x62, 0x54, 0x52, 0x43, 0x00, 0x00, 0x02, 0x04, 0x00, 0x00, 0x00, 0x10,
      0x63, 0x68, 0x72, 0x6d, 0x00, 0x00, 0x02, 0x14, 0x00, 0x00, 0x00, 0x24,
      0x6d, 0x6c, 0x75, 0x63, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
      0x00, 0x00, 0x00, 0x0c, 0x65, 0x6e, 0x55, 0x53, 0x00, 0x00, 0x00, 0x18,
      0x00, 0x00, 0x00, 0x1c, 0x00, 0x52, 0x00, 0x47, 0x00, 0x42, 0x00, 0x20,
      0x00, 0x62, 0x00, 0x75, 0x00, 0x69, 0x00, 0x6c, 0x00, 0x74, 0x00, 0x2d,
      0x00, 0x69, 0x00, 0x6e, 0x6d, 0x6c, 0x75, 0x63, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0c, 0x65, 0x6e, 0x55, 0x53,
      0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x1c, 0x00, 0x4e, 0x00, 0x6f,
      0x00, 0x20, 0x00, 0x63, 0x00, 0x6f, 0x00, 0x70, 0x00, 0x79, 0x00, 0x72,
      0x00, 0x69, 0x00, 0x67, 0x00, 0x68, 0x00, 0x74, 0x00, 0x2c, 0x00, 0x20,
      0x00, 0x75, 0x00, 0x73, 0x00, 0x65, 0x00, 0x20, 0x00, 0x66, 0x00, 0x72,
      0x00, 0x65, 0x00, 0x65, 0x00, 0x6c, 0x00, 0x79, 0x58, 0x59, 0x5a, 0x20,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf6, 0xd6, 0x00, 0x01, 0x00, 0x00,
      0x00, 0x00, 0xd3, 0x2d, 0x73, 0x66, 0x33, 0x32, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x01, 0x0c, 0x4a, 0x00, 0x00, 0x05, 0xe3, 0xff, 0xff, 0xf3, 0x2a,
      0x00, 0x00, 0x07, 0x9b, 0x00, 0x00, 0xfd, 0x87, 0xff, 0xff, 0xfb, 0xa2,
      0xff, 0xff, 0xfd, 0xa3, 0x00, 0x00, 0x03, 0xd8, 0x00, 0x00, 0xc0, 0x94,
      0x58, 0x59, 0x5a, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6f, 0x94,
      0x00, 0x00, 0x38, 0xee, 0x00, 0x00, 0x03, 0x90, 0x58, 0x59, 0x5a, 0x20,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x24, 0x9d, 0x00, 0x00, 0x0f, 0x83,
      0x00, 0x00, 0xb6, 0xbe, 0x58, 0x59, 0x5a, 0x20, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x62, 0xa5, 0x00, 0x00, 0xb7, 0x90, 0x00, 0x00, 0x18, 0xde,
      0x70, 0x61, 0x72, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x02, 0x33, 0x33, 0x63, 0x68, 0x72, 0x6d, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0xa3, 0xd7, 0x00, 0x00, 0x54, 0x7b,
      0x00, 0x00, 0x4c, 0xcd, 0x00, 0x00, 0x99, 0x9a, 0x00, 0x00, 0x26, 0x66,
      0x00, 0x00, 0x0f, 0x5c,
  };
  static const std::string profile(
      reinterpret_cast<const char*>(bytes), sizeof(bytes));
  return profile;
}

inline std::string xmp_packet() {
  return "<?xpacket begin=\"\xEF\xBB\xBF\" "
         "id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
         "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
         "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
         "<rdf:Description rdf:about=\"\" "
         "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
         "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">"
         "iipsrv metadata round-trip</rdf:li></rdf:Alt></dc:title>"
         "</rdf:Description></rdf:RDF></x:xmpmeta>"
         "<?xpacket end=\"w\"?>";
}

// A minimal little-endian TIFF/EXIF payload with an ImageDescription tag.
// This is the form stored under the "exif" metadata key (no "Exif\0\0"
// prefix).
inline std::string exif_blob() {
  const std::string description = "iipsrv metadata round-trip";
  const uint32_t ifd_offset = 8;
  const uint32_t data_offset = ifd_offset + 2 + 12 + 4;
  const uint32_t count = static_cast<uint32_t>(description.size() + 1);

  std::string blob;
  blob.push_back('I');
  blob.push_back('I');

  const auto put16 = [&blob](uint16_t value) {
    blob.push_back(static_cast<char>(value & 0xff));
    blob.push_back(static_cast<char>((value >> 8) & 0xff));
  };
  const auto put32 = [&blob](uint32_t value) {
    blob.push_back(static_cast<char>(value & 0xff));
    blob.push_back(static_cast<char>((value >> 8) & 0xff));
    blob.push_back(static_cast<char>((value >> 16) & 0xff));
    blob.push_back(static_cast<char>((value >> 24) & 0xff));
  };

  put16(0x2A);       // TIFF magic
  put32(ifd_offset); // offset to IFD0

  put16(1);          // one directory entry
  put16(0x010E);     // ImageDescription
  put16(2);          // ASCII
  put32(count);
  put32(data_offset);
  put32(0);          // no next IFD

  blob.append(description);
  blob.push_back('\0');
  return blob;
}

}  // namespace test_encoder

#endif
