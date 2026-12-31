/// RawTile class

/*  IIPImage Server

    Copyright (C) 2000-2026 Ruven Pillay.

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


#ifndef _RAWTILE_H
#define _RAWTILE_H
#include <cstring>
#include <string>
#include <cstdlib>
#include <cstdint>
#include <ctime>
#include <utility>



/// Colour spaces - GREYSCALE, sRGB and CIELAB
enum class ColorSpace { NONE, GREYSCALE, sRGB, CIELAB, BINARY };

/// File format / encoding / compression types
enum class ImageEncoding { UNSUPPORTED, RAW, TIFF, JPEG2000, JPEG, DEFLATE, PNG, WEBP, AVIF, JXL };

/// Sample types
enum class SampleType { FIXEDPOINT, FLOATINGPOINT };



/// Class to represent a single image tile
class RawTile {

 public:

  /// Name of the file from which this tile comes
  std::string filename;

  /// The width in pixels of this tile
  unsigned int width;

  /// The height in pixels of this tile
  unsigned int height;

  /// The number of channels for this tile
  int channels;

  /// The number of bits per channel for this tile
  unsigned int bpc;

  /// Sample format type (fixed or floating point)
  SampleType sampleType;

  /// Compression type
  ImageEncoding compressionType;

  /// Compression rate or quality
  int quality;

  /// Tile timestamp
  time_t timestamp;

  /// The tile number for this tile
  int tileNum;

  /// The resolution number to which this tile belongs
  int resolution;

  /// The horizontal angle to which this tile belongs
  int hSequence;

  /// The vertical angle to which this tile belongs
  int vSequence;

  /// Amount of memory actually allocated in bytes
  uint32_t capacity;

  /// The size of the data pointed to by the data pointer in bytes
  uint32_t dataLength;

  /// This tracks whether we have allocated memory locally for data
  /// or whether it is simply a pointer
  /** This is used in the destructor to make sure we deallocate correctly */
  bool memoryManaged;

  /// Pointer to the image data
  void *data;


  /// Check that this tile is safe to process: allocated buffer and valid geometry
  /** @return whether Rawtile data is valid */
  bool valid() const {
    return data && channels > 0 && width > 0 && height > 0;
  }


  /// Main constructor
  /** @param tn tile number
      @param res resolution
      @param hs horizontal sequence angle
      @param vs vertical sequence angle
      @param w tile width
      @param h tile height
      @param c number of channels
      @param b bits per channel per sample
  */
  RawTile( int tn = 0, int res = 0, int hs = 0, int vs = 0,
	   int w = 0, int h = 0, int c = 0, unsigned int b = 0 )
    : width( w ),
      height( h ),
      channels( c ),
      bpc( b ),
      sampleType( SampleType::FIXEDPOINT ),
      compressionType( ImageEncoding::RAW ),
      quality( 0 ),
      timestamp( 0 ),
      tileNum( tn ),
      resolution( res ),
      hSequence( hs ),
      vSequence( vs ),
      capacity( 0 ),
      dataLength( 0 ),
      memoryManaged( true ),
      data( NULL ) {};



  /// Destructor to free the data array if is has previously be allocated locally
  ~RawTile() {
    if( memoryManaged ) deallocate( data );
  }



  /// Copy constructor - handles copying of data buffer
  RawTile( const RawTile& tile )
    : filename( tile.filename ),
      width( tile.width ),
      height( tile.height ),
      channels( tile.channels ),
      bpc( tile.bpc ),
      sampleType( tile.sampleType ),
      compressionType( tile.compressionType ),
      quality( tile.quality ),
      timestamp( tile.timestamp ),
      tileNum( tile.tileNum ),
      resolution( tile.resolution ),
      hSequence( tile.hSequence ),
      vSequence( tile.vSequence ),
      capacity( tile.capacity ),
      dataLength( tile.dataLength ),
      memoryManaged( tile.memoryManaged ),
      data( NULL )
  {

    if( tile.data && tile.dataLength > 0 ){
      allocate( tile.dataLength );
      memcpy( data, tile.data, tile.dataLength );
      memoryManaged = true;
    }

  }



  /// Copy assignment constructor
  RawTile& operator= ( const RawTile& tile ) {

    if( this != &tile ){
      // Free any existing owned memory and drop any borrowed pointer
      if( memoryManaged ) deallocate( data );
      data = NULL;

      tileNum = tile.tileNum;
      resolution = tile.resolution;
      hSequence = tile.hSequence;
      vSequence = tile.vSequence;
      compressionType = tile.compressionType;
      quality = tile.quality;
      filename = tile.filename;
      timestamp = tile.timestamp;
      memoryManaged = tile.memoryManaged;
      dataLength = tile.dataLength;
      width = tile.width;
      height = tile.height;
      channels = tile.channels;
      bpc = tile.bpc;
      sampleType = tile.sampleType;
      capacity = tile.capacity;

      if( tile.data && tile.dataLength > 0 ){
	allocate( tile.dataLength );
	memcpy( data, tile.data, tile.dataLength );
	memoryManaged = true;
      }
    }

    return *this;
  }



  /// Allocate memory for the tile
  /** @param size size in bytes to allocate
   */
  void allocate( uint64_t size = 0 ) {

    // Round up to a whole number of storage elements: encoded data are byte
    // streams of arbitrary length, so size/2 for 16 bit may truncate and under allocate
    const uint32_t unit = ( bpc / 8 > 0 ) ? (uint32_t)( bpc / 8 ) : 1;

    // The rounded-up allocation must also fit within the uint32_t capacity field
    const uint64_t max_size = (uint64_t)UINT32_MAX - ( unit - 1 );

    if( size == 0 ){
      // Reject invalid geometry before converting negative values or overflowing
      if( width == 0 || height == 0 || channels <= 0 || bpc == 0 ) throw std::string("RawTile :: Invalid image geometry");

      const uint64_t pixels = (uint64_t) width * height;
      if( pixels > max_size / (uint64_t)channels / unit ) throw std::string("RawTile :: Pixel size too large");

      size = pixels * (uint64_t)channels * unit;
    }

    if( size > max_size ) throw std::string("RawTile :: Requested allocation size exceeds 32-bit limit");

    const uint32_t count = (uint32_t)( ( (uint64_t)size + unit - 1 ) / unit );

    switch( bpc ){
      case 32:
	if( sampleType == SampleType::FLOATINGPOINT ) data = new float[count];
	else data = new unsigned int[count];
	break;
      case 16:
	data = new unsigned short[count];
	break;
    default:
	data = new unsigned char[count];
	break;
    }

    memoryManaged = true;
    capacity = (uint32_t)( (uint64_t)count * unit );
  };



  /// Free our data buffer
  void deallocate( void*& buffer ) {

    if( buffer ){
      switch( bpc ){
        case 32:
	  if( sampleType == SampleType::FLOATINGPOINT ) delete[] (float*) buffer;
	  else delete[] (unsigned int*) buffer;
	  break;
        case 16:
	  delete[] (unsigned short*) buffer;
	  break;
        default:
	  delete[] (unsigned char*) buffer;
	  break;
      }

      buffer = NULL;
      capacity = 0;
      dataLength = 0;
    }
  };



  /// Crop tile to the defined dimensions
  /** @param w width of cropped tile
      @param h height of cropped tile
   */
  void crop( const unsigned int w, const unsigned int h ) {

    if( !valid() || w == 0 || h == 0 || w > width || h > height ) return;

    const uint64_t len = (uint64_t)w * h * channels * (bpc/8);
    const uint64_t dlen = (uint64_t)w * channels * (bpc/8);
    const uint64_t slen = (uint64_t)width * channels * (bpc/8);

    // Keep track of original data buffer and whether we manage it
    void* buffer = data;
    bool mm = memoryManaged;

    // Create a new buffer with the new size
    allocate( len );

    unsigned char* src_ptr = (unsigned char*) buffer;
    unsigned char* dst_ptr = (unsigned char*) data;

    // Copy one entire scanline at a time
    for( unsigned int i=0; i<h; i++ ){
      memcpy( dst_ptr, src_ptr, dlen );
      dst_ptr += dlen;
      src_ptr += slen;
    }

    // Delete original memory buffer
    if( mm ) deallocate( buffer );

    // Set the new tile dimensions and data storage size
    capacity = (uint32_t) len;   // Need to set this manually as deallocate sets this to zero
    dataLength = (uint32_t) len;
    width = w;
    height = h;
  };



  /// Expand monochrome 1 band image to 3 by duplicating channels
  void triplicate() {

    if( channels != 1 ) return;

    // Keep track of original data buffer and whether we manage it
    void* buffer = data;
    bool mm = memoryManaged;

    // Create a new buffer with the new size - make sure we update channel number first
    channels = 3;
    allocate();

    // Loop through each pixel and duplicate
    unsigned int len = width * height;
    unsigned char* src = (unsigned char*) buffer;
    unsigned char* dst = (unsigned char*) data;
    size_t stride = bpc / 8;

    if( bpc == 32 && sampleType == SampleType::FLOATINGPOINT ){
      float* s = (float*) buffer;
      float* d = (float*) data;
      for( uint32_t i=0; i<len; i++ ){
        float v = s[i];
        d[3*i] = d[3*i+1] = d[3*i+2] = v;
      }
    }
    else if( bpc == 32 ){
      unsigned int* s = (unsigned int*) buffer;
      unsigned int* d = (unsigned int*) data;
      for( uint32_t i=0; i<len; i++ ){
        unsigned int v = s[i];
        d[3*i] = d[3*i+1] = d[3*i+2] = v;
      }
    }
    else if( bpc == 16 ){
      unsigned short* s = (unsigned short*) buffer;
      unsigned short* d = (unsigned short*) data;
      for( uint32_t i=0; i<len; i++ ){
        unsigned short v = s[i];
        d[3*i] = d[3*i+1] = d[3*i+2] = v;
      }
    }
    else{
      for( uint32_t i=0; i<len; i++ ){
        unsigned char v = src[i];
        dst[3*i] = dst[3*i+1] = dst[3*i+2] = v;
      }
    }

    // Delete original memory buffer
    if( mm ) deallocate( buffer );

    // Set the new tile dimensions and data storage size
    capacity = (uint32_t)(len * 3 * stride);
    dataLength = capacity;
  };



  /// Overloaded equality operator
  friend int operator == ( const RawTile& A, const RawTile& B ) {
    if( (A.tileNum == B.tileNum) &&
	(A.resolution == B.resolution) &&
	(A.hSequence == B.hSequence) &&
	(A.vSequence == B.vSequence) &&
	(A.compressionType == B.compressionType) &&
	(A.quality == B.quality) &&
	(A.filename == B.filename) ){
      return 1;
    }
    else return 0;
  }



  /// Overloaded non-equality operator
  friend int operator != ( const RawTile& A, const RawTile& B ) {
    if( (A.tileNum == B.tileNum) &&
	(A.resolution == B.resolution) &&
	(A.hSequence == B.hSequence) &&
	(A.vSequence == B.vSequence) &&
	(A.compressionType == B.compressionType) &&
	(A.quality == B.quality) &&
	(A.filename == B.filename) ){
      return 0;
    }
    else return 1;
  }



  // Memory efficient move operators possible in C++11 onwards
#if (__cplusplus >= 201103L) || ((defined(_MSC_VER) && _MSC_VER >= 1900))

  /// Move constructor
  RawTile( RawTile&& tile )
    : filename( std::move( tile.filename ) ),
      width( tile.width ),
      height( tile.height ),
      channels( tile.channels ),
      bpc( tile.bpc ),
      sampleType( tile.sampleType ),
      compressionType( tile.compressionType ),
      quality( tile.quality ),
      timestamp( tile.timestamp ),
      tileNum( tile.tileNum ),
      resolution( tile.resolution ),
      hSequence( tile.hSequence ),
      vSequence( tile.vSequence ),
      capacity( tile.capacity ),
      dataLength( tile.dataLength ),
      memoryManaged( tile.memoryManaged ),
      data( NULL )
  {

    if( tile.memoryManaged ){

      // Transfer ownership of data
      data = tile.data;

      // Free data from other RawTile
      tile.data = nullptr;
      tile.dataLength = 0;
      tile.capacity = 0;
      tile.memoryManaged = false;
    }
    // Need to copy data if other tile is not owner of its data
    else if( tile.data && tile.dataLength > 0 ){
      allocate( tile.dataLength );
      memcpy( data, tile.data, tile.dataLength );
      memoryManaged = true;
    }
  }



  /// Move assignment operator
  RawTile& operator= ( RawTile&& tile ) {

    if( this != &tile ){

      // Free any existing owned memory and drop any borrowed pointer
      if( memoryManaged ) deallocate( data );
      data = NULL;

      // Use move for std::string. The other fields are of basic type
      filename = std::move( tile.filename );
      tileNum = tile.tileNum;
      resolution = tile.resolution;
      hSequence = tile.hSequence;
      vSequence = tile.vSequence;
      compressionType = tile.compressionType;
      quality = tile.quality;
      timestamp = tile.timestamp;
      memoryManaged = tile.memoryManaged;
      capacity = tile.capacity;
      dataLength = tile.dataLength;
      width = tile.width;
      height = tile.height;
      channels = tile.channels;
      bpc = tile.bpc;
      sampleType = tile.sampleType;

      if( tile.memoryManaged ){

	// Transfer ownership of raw data
	data = tile.data;

	// Free data from other tile
	tile.data = nullptr;
	tile.dataLength = 0;
	tile.capacity = 0;
	tile.memoryManaged = false;
      }
      else if( tile.data && tile.dataLength > 0 ){
	allocate( tile.dataLength );
	memcpy( data, tile.data, tile.dataLength );
	memoryManaged = 1;
      }
    }

    return *this;
  }

#endif

};


#endif
