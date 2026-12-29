/*  IIP TIFF Compressor Class:
    Handles 8, 16 or 32 bit unsigned integer, 16 and 32 bit floating point, alpha channels, ICC profiles and XMP metadata

    Copyright (C) 2024-2026 Ruven Pillay

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software Foundation,
    Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA.

*/

#include "TIFFCompressor.h"
#include "EXIF.h"

#include <algorithm>
#include <limits>


using namespace std;

extern "C" {

  static int _close( thandle_t handle ){
    return 0;
  }

  // Read function - unimplemented
  static tsize_t _read( thandle_t handle, tdata_t buf, tsize_t size ){
    return size;
  }

  // Write function
  static tsize_t _write( thandle_t handle, tdata_t buf, tsize_t length ){

    tiff_mem *memtif = (tiff_mem *) handle;

    // Reject negative or empty writes before computing buffer positions
    if( length <= 0 ) return 0;

    // Guard against overflow when computing the end position
    const toff_t needed = memtif->current + (toff_t) length;
    if( needed < memtif->current ) return 0;

    // Re-allocate extra memory if we don't have enough space
    if( needed > memtif->capacity ){
      const toff_t new_capacity = memtif->capacity + (toff_t) length;
      if( new_capacity < memtif->capacity || new_capacity < needed ) return 0;
      unsigned char* new_buffer = (unsigned char*) realloc( memtif->buffer, new_capacity );
      if( new_buffer == NULL ) return 0;
      memtif->buffer = new_buffer;
      memtif->capacity = new_capacity;
    }

    // Copy across and update our position
    memcpy( &memtif->buffer[memtif->current], buf, length );
    memtif->current += length;

    // Make sure our end marker is up to date
    if( memtif->end < memtif->current ) memtif->end = memtif->current;

    return length;
  }

  // Seek function
  static toff_t _seek( thandle_t handle, toff_t offset, int whence ){

    tiff_mem *memtif = (tiff_mem *) handle;

    switch( whence ){
      // From beginning of stream
      case SEEK_SET:
	memtif->current = offset;
	break;
      // Relative to current position
      case SEEK_CUR:
	memtif->current = memtif->current + offset;
        break;
      // Relative to end of stream
      case SEEK_END:
	memtif->current = memtif->end + offset;
        break;
    }

    if( memtif->current > 0 && memtif->current < memtif->capacity ) return memtif->current;
    else return -1;
  }

  static toff_t _size( thandle_t handle ){
    tiff_mem *memtif = (tiff_mem *) handle;
    return memtif->capacity;
  }

  // Map function - unimplemented
  static int _map( thandle_t handle, tdata_t* base, toff_t* psiz ){
    return 0;
  }

  // Map function - unimplemented
  static void _unmap( thandle_t handle, tdata_t base, toff_t psize ){
  }

}



namespace {

  // Convert a 32 bit float to an IEEE 754 binary16 (half precision) bit pattern
  static uint16_t floatToHalf( float v ){

    uint32_t bits;
    memcpy( &bits, &v, sizeof(bits) );
    const uint32_t sign = (bits >> 16) & 0x8000u;
    const int exp = (int)( (bits >> 23) & 0xFFu ) - 112;   // float bias 127 -> half bias 15
    uint32_t mant = bits & 0x7FFFFFu;

    if( exp >= 31 ){
      // Overflow to +/-Infinity for finite float32 values (|v| >= 65536.0).
      // Only a true float32 Inf/NaN has exp == 143 (exponent field 0xFF):
      // preserve those instead of mapping finite values onto quiet NaN.
      if( exp == 143 ) return (uint16_t)( sign | 0x7C00u | (mant ? 0x0200u : 0u) );  // Inf or NaN
      return (uint16_t)( sign | 0x7C00u );                                           // overflow to Inf
    }
    if( exp <= 0 ){
      if( exp < -10 ) return (uint16_t) sign;              // underflow to zero
      mant |= 0x800000u;
      const unsigned int shift = (unsigned int)( 14 - exp );
      uint32_t h = mant >> shift;
      if( (mant >> (shift-1)) & 1u ) ++h;                  // round to nearest
      return (uint16_t)( sign | h );
    }

    uint32_t h = ((uint32_t)exp << 10) | (mant >> 13);
    if( (mant >> 12) & 1u ) ++h;                           // round to nearest
    return (uint16_t)( sign | h );
  }


  // Convert float32 samples to binary16 in place. Safe, as each 16 bit result
  // is written no further than half way into its 32 bit source sample: reading
  // bytes [4i, 4i+4) and writing [2i, 2i+2) for sample i means the source of a
  // later sample is never overwritten. No additional memory used
  static void convertToHalfInPlace( float* data, size_t count ){
    unsigned char* out = (unsigned char*) data;
    for( size_t i=0; i<count; ++i ){
      const uint16_t h = floatToHalf( data[i] );
      memcpy( &out[2*i], &h, sizeof(h) );
    }
  }

} // namespace



void TIFFCompressor::configure( const RawTile &rawtile )
{
  // Must stay first: exif::write() ends with TIFFCreateDirectory(), which
  // discards any main directory tags set before it.
  writeExifMetadata();

  // Set basic TIFF metadata tags
  TIFFSetField( tiff, TIFFTAG_IMAGEWIDTH, rawtile.width );              // width of the image
  TIFFSetField( tiff, TIFFTAG_IMAGELENGTH, rawtile.height );            // height of the image
  TIFFSetField( tiff, TIFFTAG_SAMPLESPERPIXEL, rawtile.channels );      // number of channels per pixel
  TIFFSetField( tiff, TIFFTAG_BITSPERSAMPLE, (uint16_t)( bpc ? bpc : rawtile.bpc ) );  // bits per channel
  TIFFSetField( tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT );       // origin of the image.

  // Set photometric interpretation. For color images, specify RGB
  // Otherwise for greyscale or multispectral specify greyscale
  if( rawtile.channels == 3 || rawtile.channels == 4 ){
    TIFFSetField( tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB );
  }
  else{
    TIFFSetField( tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK );
  }

  // Assume 2 or 4 band images contain alpha channels
  if( rawtile.channels == 2 || rawtile.channels == 4 ){
    static const uint16_t alpha[1] = {EXTRASAMPLE_UNASSALPHA};
    TIFFSetField( tiff, TIFFTAG_EXTRASAMPLES, 1, alpha );
  }

  // Fixed or floating type
  uint16_t sampleFormat = (rawtile.sampleType == SampleType::FLOATINGPOINT) ? SAMPLEFORMAT_IEEEFP : SAMPLEFORMAT_UINT;
  TIFFSetField( tiff, TIFFTAG_SAMPLEFORMAT, sampleFormat );

  // Set compression type
  TIFFSetField( tiff, TIFFTAG_COMPRESSION, compression );

  // Set compression level for supported schemes
  if( compression == COMPRESSION_ADOBE_DEFLATE ) TIFFSetField( tiff, TIFFTAG_ZIPQUALITY, Q );
  else if( compression == COMPRESSION_ZSTD ) TIFFSetField( tiff, TIFFTAG_ZSTD_LEVEL, Q );
  else if( compression == COMPRESSION_WEBP ) TIFFSetField( tiff, TIFFTAG_WEBP_LEVEL, Q );
  else if( compression == COMPRESSION_JPEG ){
    TIFFSetField( tiff, TIFFTAG_JPEGQUALITY, Q );
    TIFFSetField( tiff, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB ); // Set YCbCr encoding
  }

  // Add contextual metadata
  writeMetadata();

  // Write DPI
  writeResolution();

  // Add any ICC profile
  writeICCProfile();

  // Add any XMP chunk
  writeXMPMetadata();
}



void TIFFCompressor::InitCompression( const RawTile &rawtile, unsigned int strip_height )
{
  // Initialize dest counters to zero
  dest.current = 0;
  dest.end = 0;

  // Calculate necessary buffer size (using 64 bit arithmetic): add 4K for TIFF and metadata overhead.
  const uint64_t row_bytes = (uint64_t) rawtile.width * rawtile.channels * ((bpc ? bpc : rawtile.bpc) / 8);
  dest.capacity = (toff_t)( row_bytes * strip_height ) + icc.size() + xmp.size() + exif.size() + 4096;

  // Initialize our buffer
  dest.buffer = (unsigned char*) malloc( dest.capacity );
  if( !dest.buffer ) throw string( "TIFFCompressor :: Unable to allocate memory for buffer" );

  // Set mode to write and disable memory mapping
  tiff = TIFFClientOpen( "_", "wm", (thandle_t) &dest,
			 _read,
			 _write,
			 _seek,
			 _close,
			 _size,
			 _map,
			 _unmap );
  if( !tiff ) throw string( "TIFFCompressor :: Unable to open TIFF client" );

  // Setup encoding configuration
  configure( rawtile );

  // Convert 32 bit float samples to half precision in place:
  // bpc holds the encoded depth override (16 for 16 bit float output) and
  // the in-place conversion resizes the caller's sample buffer to 16 bits,
  // so all strip offsets below are in units of the encoded sample size.
  if( bpc == 16 && rawtile.sampleType == SampleType::FLOATINGPOINT ){
    const size_t samples = (size_t) rawtile.width * rawtile.height * rawtile.channels;
    convertToHalfInPlace( (float*) rawtile.data, samples );
  }

  // Encode as strips - multiply default (which aims for 8kB strips) by 64 for 512kB strips
  uint32_t strip_size = TIFFDefaultStripSize( tiff, 0 ) * 64;

  // We encode strip-wise (a strip can consist of multiple lines)
  TIFFSetField( tiff, TIFFTAG_ROWSPERSTRIP, strip_size );

  // Calculate number strips and number of bytes per strip
  tstrip_t nstrips = (tstrip_t)( (rawtile.height / strip_size) + ( (rawtile.height%strip_size==0) ? 0 : 1 ) );
  const uint64_t total_bytes = row_bytes * rawtile.height;

  // Write entire TIFF file as TIFF "strips"
  size_t index = 0;
  for( tstrip_t n=0; n<nstrips; n++ ){

    // Final strip may contain fewer bytes
    const size_t nbytes = ( n == nstrips-1 ) ? (size_t)( total_bytes - index ) : (size_t)( row_bytes * strip_size );

    // Make sure we don't run beyond our buffer size
    if( index + nbytes > dest.capacity ){
      TIFFClose( tiff );
      tiff = NULL;
      free( dest.buffer );  // Free our memory buffer
      dest.buffer = NULL;
      throw string( "TIFFCompressor :: Insufficient memory allocated to buffer for TIFFWriteEncodedStrip()" );
    }

    if( TIFFWriteEncodedStrip( tiff, n, (tdata_t) &((unsigned char*)rawtile.data)[index], (tmsize_t) nbytes ) != (tmsize_t) nbytes ){
      TIFFClose( tiff );
      tiff = NULL;
      free( dest.buffer );  // Free our memory buffer
      dest.buffer = NULL;
      throw string( "TIFFCompressor :: TIFFWriteEncodedStrip() error" );
    }
    index += nbytes;
  }

  // Encoding has fully finished, so close
  TIFFClose( tiff );
  tiff = NULL;

  height = rawtile.height;
  current_chunk = 0;
  chunk_size = 0;
}



unsigned int TIFFCompressor::CompressStrip( unsigned char *source, unsigned char **output,
                                            unsigned int tile_height )
{
  if( height == 0 ) throw string( "TIFFCompressor :: Invalid zero-height tile" );

  // Initialize our chunk size only once at the start of the sequence
  if( current_chunk == 0 ){
    const uint64_t desired = ( (uint64_t) dest.end * tile_height ) / height;
    chunk_size = (unsigned int) std::min<uint64_t>( desired, std::numeric_limits<unsigned int>::max() );
  }

  // Clamp to the bytes remaining without subtracting from a zero length.
  if( current_chunk >= dest.end ) chunk_size = 0;
  else if( chunk_size > dest.end - current_chunk ) chunk_size = (unsigned int)( dest.end - current_chunk );

  *output = chunk_size ? dest.buffer + current_chunk : NULL;
  current_chunk += chunk_size;

  return chunk_size;
}



unsigned int TIFFCompressor::Finish( unsigned char **output )
{
  *output = NULL;

  // Output any remaining bytes
  if( current_chunk < dest.end ){
    chunk_size = dest.end - current_chunk;
    *output = dest.buffer + current_chunk;
    current_chunk += chunk_size;
  }
  else chunk_size = 0;

  return chunk_size;
}



unsigned int TIFFCompressor::Compress( RawTile& rawtile )
{
  // Initialize dest counters to zero
  dest.current = 0;
  dest.end = 0;

  // Calculate buffer size necessary - add 1K for TIFF and metadata overhead.
  // Use 64 bit arithmetic as the raw image size can exceed 4GB. Sample size
  // is the encoded depth (the bpc override, or the tile's depth if unset).
  const uint64_t data_bytes = (uint64_t) rawtile.width * rawtile.height * rawtile.channels * ((bpc ? bpc : rawtile.bpc) / 8);
  dest.capacity = (toff_t) data_bytes + icc.size() + xmp.size() + exif.size() + 1024;

  // Initialize our tile buffer
  dest.buffer = (unsigned char*) malloc( dest.capacity );
  if( !dest.buffer ) throw string( "TIFFCompressor :: Unable to allocate memory for buffer" );

  // Set mode to write and disable memory mapping
  tiff = TIFFClientOpen( "_", "wm", (thandle_t) &dest,
			 _read,
			 _write,
			 _seek,
			 _close,
			 _size,
			 _map,
			 _unmap );
  if( !tiff ) throw string( "TIFFCompressor :: Unable to open TIFF client" );

  // Setup encoding configuration
  configure( rawtile );

  // In compress() function we encode in a single pass (strip)
  TIFFSetField( tiff, TIFFTAG_ROWSPERSTRIP, rawtile.height );

  // Convert 32 bit float samples to half precision in place:
  // bpc holds the encoded depth override (16 for 16 bit float output). The
  // in-place conversion resizes the sample buffer to 16 bits, so the strip
  // is written from rawtile.data at half the samples' byte size.
  if( bpc == 16 && rawtile.sampleType == SampleType::FLOATINGPOINT ){
    const size_t samples = (size_t) rawtile.width * rawtile.height * rawtile.channels;
    convertToHalfInPlace( (float*) rawtile.data, samples );
  }

  // Write entire tile as a single TIFF "strip"
  if( TIFFWriteEncodedStrip( tiff, 0, (tdata_t) rawtile.data, (tmsize_t) data_bytes ) != (tmsize_t) data_bytes ){
    TIFFClose( tiff );
    tiff = NULL;
    free( dest.buffer );
    dest.buffer = NULL;
    throw string( "TIFFCompressor :: TIFFWriteEncodedStrip() error" );
  }

  // Finish up and close image
  TIFFClose( tiff );
  tiff = NULL;

  // RawTile sizes are 32 bit, so refuse to silently truncate an oversized encoding
  if( dest.end > std::numeric_limits<uint32_t>::max() ){
    free( dest.buffer );
    dest.buffer = NULL;
    throw string( "TIFFCompressor :: Encoded TIFF exceeds maximum tile size" );
  }

  // Allocate the appropriate amount of memory if the encoded TIFF is larger than the raw image buffer
  const uint32_t len = (uint32_t) dest.end;
  if( len > rawtile.capacity ){
    if( rawtile.memoryManaged ) rawtile.deallocate( rawtile.data );
    rawtile.allocate( len );
  }

  // Copy data back into tile
  memcpy( rawtile.data, dest.buffer, len );

  // Free our memory buffer
  free( dest.buffer );
  dest.buffer = NULL;

  // Update data size, encoding type and compression level
  rawtile.dataLength = len;
  rawtile.compressionType = ImageEncoding::TIFF;
  rawtile.quality = this->Q;

  return rawtile.dataLength;

}



/// Write general metadata
void TIFFCompressor::writeMetadata()
{
  // Add optional metadata - create map of iipsrv index keys and their corresponding TIFF tags
  static const char *keys[8] = { "creator", "rights", "date", "description", "title", "pagename", "make", "model" };
  static const ttag_t tags[8] = { TIFFTAG_ARTIST, TIFFTAG_COPYRIGHT, TIFFTAG_DATETIME, TIFFTAG_IMAGEDESCRIPTION,
				  TIFFTAG_DOCUMENTNAME, TIFFTAG_PAGENAME, TIFFTAG_MAKE, TIFFTAG_MODEL };

  for( int n=0; n<8; n++ ){
    std::map<const std::string, const std::string> :: const_iterator it = metadata.find( keys[n] );
    if( it != metadata.end() ) TIFFSetField( tiff, tags[n], it->second.c_str() );
  }

  // Set iipsrv version
  TIFFSetField( tiff, TIFFTAG_SOFTWARE, "iipsrv/" VERSION );
}



/// Write ICC profile
void TIFFCompressor::writeICCProfile()
{
  // Skip if profile embedding disabled or if profile does not exist
  if( !embedICC || icc.empty() ) return;

  if( TIFFSetField( tiff, TIFFTAG_ICCPROFILE, icc.size(), icc.c_str() ) != 1 ){
    throw string( "TIFFCompressor :: Error writing ICC profile" );
  }
}



/// Write XMP profile
void TIFFCompressor::writeXMPMetadata()
{
  // Skip if XMP embedding disabled or if XMP chunk does not exist
  if( !embedXMP || xmp.empty() ) return;

  if( TIFFSetField( tiff, TIFFTAG_XMLPACKET, xmp.size(), xmp.c_str() ) != 1 ){
    throw string( "TIFFCompressor :: Error writing XMP tag" );
  }
}


void TIFFCompressor::writeExifMetadata()
{
  if( !embedEXIF || exif.empty() ) return;

  uint64_t exif_offset = 0;
  uint64_t gps_offset = 0;
  if( !exif::write( tiff, exif, exif_offset, gps_offset ) ) return;

  if( exif_offset != 0 && TIFFSetField( tiff, TIFFTAG_EXIFIFD, exif_offset ) != 1 ){
    throw string( "TIFFCompressor :: Error writing EXIF tag" );
  }
  if( gps_offset != 0 && TIFFSetField( tiff, TIFFTAG_GPSIFD, gps_offset ) != 1 ){
    throw string( "TIFFCompressor :: Error writing GPS tag" );
  }
}



/// Write DPI
void TIFFCompressor::writeResolution()
{
  // Set physical resolution
  if( dpi_x || dpi_y ){
    TIFFSetField( tiff, TIFFTAG_RESOLUTIONUNIT, RESUNIT_CENTIMETER );  // set resolution to cm
    TIFFSetField( tiff, TIFFTAG_XRESOLUTION, dpi_x );
    TIFFSetField( tiff, TIFFTAG_YRESOLUTION, dpi_y );
  }
}
