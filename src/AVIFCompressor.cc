/*  IIP AVIF Compressor Class:
    Handles alpha channels, ICC profiles and XMP metadata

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


#include "AVIFCompressor.h"
#include <limits>

#if HAVE_STL_THREAD
#include <thread>
#endif

using namespace std;


/// Initialize chunk-based encoding for the CVT handler
void AVIFCompressor::InitCompression( const RawTile& rawtile, unsigned int strip_height ){

  // Free any previously compressed output buffer from an earlier request
  if( tile.memoryManaged ) tile.deallocate( tile.data );

  // Compress into a temporary tile copy so we never mutate the const input rawtile
  RawTile copy( rawtile );
  this->Compress( copy );

  tile = std::move( copy );

  current_chunk = 0;
  chunk_size = 0;
}



/// libavif cannot handle line or region-based encoding, so simulate strip-based output using byte chunks
unsigned int AVIFCompressor::CompressStrip( unsigned char* source, unsigned char** output, unsigned int tile_height ){

  if( tile.height == 0 ) throw string( "AVIFCompressor :: Invalid zero-height tile" );

  // Initialize our chunk size only once at the start of the sequence
  if( current_chunk == 0 ){
    chunk_size = (unsigned int)( ( (uint64_t) tile.dataLength * tile_height + (tile_height / 2) ) / tile.height );
  }

  // Clamp to the bytes remaining without subtracting from a zero length.
  if( current_chunk >= tile.dataLength ) chunk_size = 0;
  else if( chunk_size > tile.dataLength - current_chunk ) chunk_size = tile.dataLength - current_chunk;

  // Return a slice of the encoded tile directly
  unsigned char* data = (unsigned char*) tile.data;
  *output = chunk_size ? data + current_chunk : NULL;
  current_chunk += chunk_size;

  return chunk_size;
}



unsigned int AVIFCompressor::Finish( unsigned char** output ){

  *output = NULL;

  // Output any remaining bytes
  if( current_chunk < tile.dataLength ){
    unsigned char* data = (unsigned char*) tile.data;
    chunk_size = tile.dataLength - current_chunk;
    *output = data + current_chunk;
    current_chunk += chunk_size;
    return chunk_size;
  }

  chunk_size = 0;
  return 0;
}



/// Compress a single tile of data
unsigned int AVIFCompressor::Compress( RawTile& rawtile ){

  if( !supportsBitDepth( rawtile.bpc, rawtile.sampleType ) ){
    throw string( "AVIFCompressor :: Unsupported sample type and bit depth. AVIF supports 8 and 12 bit fixed point (16 bit is encoded as 12 bit)" );
  }

  avifResult OK;
  avifRWData output = AVIF_DATA_EMPTY;
  try {

    // Initialize image structure
    avifPixelFormat format = AVIF_PIXEL_FORMAT_YUV420;

#if AVIF_VERSION_MAJOR >= 1
    // Use full 4:4:4 sampling for lossless
    if( this->Q == -1 ) format = AVIF_PIXEL_FORMAT_YUV444;
#endif

    if( rawtile.channels == 1 ) format = AVIF_PIXEL_FORMAT_YUV400;

    // AV1 supports a maximum of 12 bits per channel. For 16 bit input, keep the
    // RGB input depth at 16 and let libavif rescale to 12 bits during the RGB to
    // YUV conversion
    const unsigned int output_depth = ( rawtile.bpc > 12 ) ? 12 : rawtile.bpc;

    // Create our image structure
    avif = avifImageCreate( (uint32_t) rawtile.width, (uint32_t) rawtile.height, (uint32_t) output_depth, format );
    if( !avif ) throw string( "AVIFCompressor :: avifImageCreate() error" );

    // Use an identity matrix and full range for lossless colour images so that
    // the RGB to YUV conversion is reversible without any rounding error
#if AVIF_VERSION_MAJOR >= 1
    if( this->Q == -1 && rawtile.channels >= 3 ){
      avif->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_IDENTITY;
      avif->yuvRange = AVIF_RANGE_FULL;
    }
#endif

    avifRGBImage rgb;
    avifRGBImageSetDefaults( &rgb, avif );

    // avifRGBImageSetDefaults() uses the output AVIF image depth. The RGB input can have
    // a different depth (for example 16 bit input encoded as 12 bit AVIF), so override it
    rgb.depth = rawtile.bpc;
    rgb.isFloat = AVIF_FALSE;


    // Set channel layout
    rgb.format = (rawtile.channels==4) ? AVIF_RGB_FORMAT_RGBA : AVIF_RGB_FORMAT_RGB;


    // Monochrome single band input not directly supported - duplicate to 3 identical bands
    if( rawtile.channels == 1 ) rawtile.triplicate();

#if AVIF_VERSION_MAJOR >= 1
    rgb.chromaDownsampling = AVIF_CHROMA_DOWNSAMPLING_FASTEST;
#endif
    rgb.rowBytes = rawtile.width * rawtile.channels * (rawtile.bpc/8);
    rgb.pixels = (uint8_t*) rawtile.data;  // rgb.pixels type is uint8_t even for 10 bit AVIF


    // Initialize encoder
    encoder = avifEncoderCreate();
    if( !encoder ){
      throw string( "AVIFCompressor :: avifEncoderCreate() error" );
    }

    // Set our encoder options
    encoder->codecChoice = this->codec;
    encoder->speed = AVIF_SPEED_FASTEST;


    // Auto-tiling and Quality parameter only exists in version 1 onwards
#if AVIF_VERSION_MAJOR >= 1
    encoder->autoTiling = true;
    if( this->Q == -1 ){
      encoder->quality = AVIF_QUALITY_LOSSLESS;
      encoder->qualityAlpha = AVIF_QUALITY_LOSSLESS;
      encoder->maxQuantizer = AVIF_QUANTIZER_LOSSLESS;
      encoder->maxQuantizerAlpha = AVIF_QUANTIZER_LOSSLESS;
    }
    else encoder->quality = this->Q;
#else
    encoder->maxQuantizer = AVIF_QUANTIZER_WORST_QUALITY;
#endif

    // Set threading concurrency
#if AVIF_VERSION_MAJOR >= 1 && HAVE_STL_THREAD
    rgb.maxThreads = std::thread::hardware_concurrency();
#if AVIF_VERSION < 1010000
    // libavif before 1.1.0 passes maxThreads straight to libaom, which fails
    // above MAX_NUM_THREADS (64). Newer versions clamp it internally.
    if( rgb.maxThreads > 64 ) rgb.maxThreads = 64;
#endif
    encoder->maxThreads = rgb.maxThreads;
#endif


    if( (OK=avifImageRGBToYUV( avif, &rgb )) != AVIF_RESULT_OK ){
      throw string( "Failed to convert to YUV(A) " + string(avifResultToString(OK)) );
    }


    // Add ICC profile and XMP metadata to our image
    writeICCProfile();
    writeXMPMetadata();
    writeExifMetadata();


    if( (OK=avifEncoderAddImage( encoder, avif, 1, AVIF_ADD_IMAGE_FLAG_SINGLE )) != AVIF_RESULT_OK ){
      throw string( "AVIFCompressor :: Failed to add image to encoder: " + string(avifResultToString(OK)) );
    }

    if( (OK=avifEncoderFinish( encoder, &output )) != AVIF_RESULT_OK ){
      throw string( "AVIFCompressor :: Failed to finish encode: " + string(avifResultToString(OK)) );
    }


    // Make sure encoded size is not too large for RawTile
    if( output.size > std::numeric_limits<uint32_t>::max() ){
      throw string( "AVIFCompressor :: Output too large" );
    }


    // If the input buffer was allocated for 16 bit samples, or if the output
    // does not fit, allocate a correctly sized buffer using RawTile::allocate()
    // so that deallocate() uses the matching element type
    if( rawtile.bpc != 8 || output.size > rawtile.capacity ){
      if( rawtile.memoryManaged ) rawtile.deallocate( rawtile.data );
      rawtile.allocate( (uint32_t) output.size );
      memcpy( rawtile.data, output.data, output.size );
    }
    else{
      memcpy( rawtile.data, output.data, output.size );
    }

    rawtile.dataLength = (uint32_t) output.size;
  }
  catch( ... ){
    if( avif ){ avifImageDestroy( avif ); avif = NULL; }
    if( encoder ){ avifEncoderDestroy( encoder ); encoder = NULL; }
    avifRWDataFree( &output );
    throw;
  }

  if( avif ){ avifImageDestroy( avif ); avif = NULL; }
  if( encoder ){ avifEncoderDestroy( encoder ); encoder = NULL; }
  avifRWDataFree( &output );

  // Return our compressed tile
  rawtile.quality = this->Q;
  rawtile.compressionType = ImageEncoding::AVIF;
  return rawtile.dataLength;
}



/// Write ICC profile
void AVIFCompressor::writeICCProfile()
{
  if( !embedICC || icc.empty() ) return;

  size_t len = icc.size();

#if AVIF_VERSION_MAJOR < 1
  // No return from version < 1
  avifImageSetProfileICC( avif, (const uint8_t*) icc.c_str(), len );
#else
  if( avifImageSetProfileICC( avif, (const uint8_t*) icc.c_str(), len ) != AVIF_RESULT_OK ){
    throw string( "AVIFCompressor :: Error adding ICC profile" );
  }
#endif
}



/// Write XMP metadata
void AVIFCompressor::writeXMPMetadata()
{
  if( !embedXMP || xmp.empty() ) return;

  size_t len = xmp.size();

#if AVIF_VERSION_MAJOR < 1
  // No return from version < 1
  avifImageSetMetadataXMP( avif, (const uint8_t*) xmp.c_str(), len );
#else  
  if( avifImageSetMetadataXMP( avif, (const uint8_t*) xmp.c_str(), len ) != AVIF_RESULT_OK ){
    throw string( "AVIFCompressor :: Error adding XMP metadata" );
  }
#endif
}



/// Write EXIF metadata
void AVIFCompressor::writeExifMetadata()
{
  if( !embedEXIF || exif.empty() ) return;

  size_t len = exif.size();

#if AVIF_VERSION_MAJOR < 1
  // No return from version < 1
  avifImageSetMetadataExif( avif, (const uint8_t*) exif.c_str(), len );
#else
  if( avifImageSetMetadataExif( avif, (const uint8_t*) exif.c_str(), len ) != AVIF_RESULT_OK ){
    throw string( "AVIFCompressor :: Error adding EXIF metadata" );
  }
#endif
}
