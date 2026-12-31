// Member functions for TPTImage.h

/*  IIP Server: Tiled Pyramidal TIFF handler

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


#include "TPTImage.h"
#include "EXIF.h"
#include "Logger.h"
#include <cstring>
#include <limits>
#include <sstream>

using namespace std;


/* Set our TIFF open mode to read-only (r), no memory mapping (m) and on-demand strip/tile offset/bytecount array loading (O):
   Memory mapping makes the kind of sparse random access we require for iipsrv slower
   On-demand loading (available in libtiff 4.1.0) enables significantly faster loading of very large TIFF files
*/
static const char* mode = "rmO";


// Reference our logging object
extern Logger logfile;


// Log libtiff messages to our Logger
static void tiffMessageHandler( const char* level, const char* module, const char* fmt, va_list args ){
  if( IIPImage::logging ){
    char buffer[1024];
    vsnprintf( buffer, sizeof(buffer), fmt, args );
    logfile << "TPTImage :: TIFF " << level;
    if( module != NULL ) logfile << " in " << module;
    logfile << ": " << buffer << endl;
  }
}

// Error handler - uses shared message handler
static void errorHandler( const char* module, const char* fmt, va_list args ){
  tiffMessageHandler( "error", module, fmt, args );
}

// Warning handler - uses shared message handler
static void warningHandler( const char* module, const char* fmt, va_list args ){
  tiffMessageHandler( "warning", module, fmt, args );
}


// Return to the directory we were in before EXIF extraction, falling back to
// the root directory if that fails
static void restoreExifDirectory( TIFF* tiff, uint64_t offset ){
  if( tiff == NULL ) return;
  if( offset != 0 && TIFFSetSubDirectory( tiff, offset ) == 1 ) return;
  TIFFSetDirectory( tiff, 0 );
}


// Inline helper function to count leading zero bits in a non-zero 32-bit value
static inline uint32_t leadingZeros( uint32_t v )
{
  uint32_t n = 0;
  if( v <= 0x0000FFFFu ){ n += 16; v <<= 16; }
  if( v <= 0x00FFFFFFu ){ n +=  8; v <<=  8; }
  if( v <= 0x0FFFFFFFu ){ n +=  4; v <<=  4; }
  if( v <= 0x3FFFFFFFu ){ n +=  2; v <<=  2; }
  if( v <= 0x7FFFFFFFu ){ n +=  1; }
  return n;
}


// Convert a single IEEE 754 binary16 16 bit half float to a full 32-bit float.
// Input is host byte order 16-bit uint16_t. Integer-only implementation to avoid
// union type punning and dependence on floating point multiply behaviour which
// can be modified with compiler flags such as --ffast-math
static inline float halfToFloat( uint16_t h )
{
  const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
  const uint32_t exp  = (uint32_t)(h >> 10) & 0x1Fu;
  const uint32_t mant = (uint32_t)(h & 0x03FFu);
  uint32_t bits;

  if( exp == 0 ){
    // Zero or subnormal: normalize the mantissa before rebasing the exponent
    if( mant == 0 ) bits = sign;
    else{
      const uint32_t lz = leadingZeros( mant );
      bits = sign | ((134u - lz) << 23) | (((mant << (lz - 21u)) & 0x03FFu) << 13);
    }
  }
  else if( exp == 31 ){
    // Infinity or NaN - preserve the payload
    bits = sign | 0x7F800000u | (mant << 13);
  }
  else{
    // Normal number - rebias the exponent from 15 to 127
    bits = sign | ((exp + 112u) << 23) | (mant << 13);
  }

  float f;
  memcpy( &f, &bits, sizeof(f) );
  return f;
}


// Set up error and warning handlers for libtiff
void TPTImage::setupLogging(){
  TIFFSetErrorHandler( errorHandler );
  TIFFSetWarningHandler( warningHandler );
}



void TPTImage::openImage()
{
  // Insist that the tiff pointer be NULL
  if( tiff ) throw file_error( "TPTImage :: tiff pointer is not NULL" );

  string filename = getFileName( currentX, currentY );

  // Update our timestamp
  updateTimestamp( filename );

  // Try to open and allocate a buffer
  if( ( tiff = TIFFOpen( filename.c_str(), mode ) ) == NULL ){
    throw file_error( "TPTImage :: TIFFOpen() failed for: " + filename );
  }

  // Load our metadata if not already loaded
  if( bpc == 0 ) loadImageInfo( currentX, currentY );

  // Insist on a tiled image
  if( (tile_widths[0] == 0) && (tile_heights[0] == 0) ){
    throw file_error( "TPTImage :: Image is not tiled" );
  }

  isSet = true;

}


void TPTImage::loadImageInfo( int seq, int ang )
{
  tdir_t current_dir;
  int count = 0;
  uint16_t colour, samplesperpixel, bitspersample;
  uint16_t sampleformat = SAMPLEFORMAT_UINT;
  double *sminvalue = NULL, *smaxvalue = NULL;
  double scale;
  unsigned int tw, th, w, h;
  const char *tmp = NULL;

  currentX = seq;
  currentY = ang;

  // Get various essential image parameters
  TIFFGetField( tiff, TIFFTAG_IMAGEWIDTH, &w );
  TIFFGetField( tiff, TIFFTAG_IMAGELENGTH, &h );
  TIFFGetField( tiff, TIFFTAG_SAMPLESPERPIXEL, &samplesperpixel );
  TIFFGetField( tiff, TIFFTAG_BITSPERSAMPLE, &bitspersample );
  TIFFGetField( tiff, TIFFTAG_PHOTOMETRIC, &colour );
  TIFFGetField( tiff, TIFFTAG_SAMPLEFORMAT, &sampleformat );
  TIFFGetField( tiff, TIFFTAG_XRESOLUTION, &dpi_x );
  TIFFGetField( tiff, TIFFTAG_YRESOLUTION, &dpi_y );
  TIFFGetField( tiff, TIFFTAG_RESOLUTIONUNIT, &dpi_units );

  // If image is untiled, set tile sizes to zero
  if( TIFFGetField( tiff, TIFFTAG_TILEWIDTH, &tw ) == 0 ) tw = 0;
  if( TIFFGetField( tiff, TIFFTAG_TILELENGTH, &th ) == 0 ) th = 0;

  // Units for libtiff are 1=unknown, 2=DPI and 3=pixels/cm, whereas we want 0=unknown, 1=DPI and 2=pixels/cm
  dpi_units--;

  // We have to do this conversion explicitly to avoid problems on Mac OS X
  channels = (unsigned int) samplesperpixel;
  bpc = (unsigned int) bitspersample;
  sampleType = (sampleformat==3) ? SampleType::FLOATINGPOINT : SampleType::FIXEDPOINT;

  // Check for the no. of resolutions in the pyramidal image
  current_dir = TIFFCurrentDirectory( tiff );

  // In order to get our list of image sizes, make sure we start in the first TIFF directory
  if( current_dir != 0 ){
    if( !TIFFSetDirectory( tiff, 0 ) ) throw file_error( "TPTImage :: TIFFSetDirectory() failed" );
  }


  // Empty any existing list of available resolution sizes
  image_widths.clear();
  image_heights.clear();
  tile_widths.clear();
  tile_heights.clear();

  // Store the list of image dimensions available, starting with the full resolution
  image_widths.push_back( w );
  image_heights.push_back( h );
  tile_widths.push_back( tw );
  tile_heights.push_back( th );

  // Add this to our list of valid resolutions
  resolution_ids.push_back( 0 );

  // Sub-resolutions can either be stored within the SubIFDs of a top-level IFD or in separate top-level IFDs.
  // Check first for sub-resolution levels stored within SubIFDs (as used by OME-TIFF).
  // In these files, the full resolution image is stored in the first IFD and subsequent
  // resolutions are stored in SubIFDs
  loadSubIFDs();
  subifd_ifd = 0;

  if( subifds.size() > 0 ){
    // Start from 1 as the top-level IFD already holds the full resolution image
    for( unsigned int n = 1; n<subifds.size(); n++ ){
      if( TIFFSetSubDirectory( tiff, subifds[n] ) ){
	uint32_t stype;
	// Only use valid reduced image subfile types
	if( (TIFFGetField( tiff, TIFFTAG_SUBFILETYPE, &stype ) == 1) && (stype == 0x01) ){

	  // Store exact image size for each resolution level
	  TIFFGetField( tiff, TIFFTAG_IMAGEWIDTH, &w );
	  TIFFGetField( tiff, TIFFTAG_IMAGELENGTH, &h );
	  image_widths.push_back( w );
	  image_heights.push_back( h );

	  // Tile sizes can vary between resolutions
	  TIFFGetField( tiff, TIFFTAG_TILEWIDTH, &tw );
	  TIFFGetField( tiff, TIFFTAG_TILELENGTH, &th );
	  tile_widths.push_back( tw );
	  tile_heights.push_back( th );

	  count++;
	}
      }
    }

    // If there are valid SubIFDs, tag this image appropriately and check whether we have a stack of images
    if( count > 0 ){
      pyramid = SUBIFD;
      loadStackInfo();
    }

    // Reset to first TIFF directory
    if( !TIFFSetDirectory( tiff, 0 ) ) throw file_error( "TPTImage :: TIFFSetDirectory() failed" );
  }

  // If there are no SubIFD resolutions, look for them in the main sequence of IFD TIFF directories
  if( pyramid == NORMAL ){
    for( count = 0; TIFFReadDirectory( tiff ); count++ ){

      // Only use tiled IFD directories
      if( ( TIFFGetField( tiff, TIFFTAG_TILEWIDTH, &tw ) == 1 ) &&
	  ( TIFFGetField( tiff, TIFFTAG_TILELENGTH, &th ) == 1 ) ){

	// Tile sizes can vary between resolutions
	tile_widths.push_back( tw );
	tile_heights.push_back( th );

	// Store exact image size for each resolution level
	TIFFGetField( tiff, TIFFTAG_IMAGEWIDTH, &w );
	TIFFGetField( tiff, TIFFTAG_IMAGELENGTH, &h );
	image_widths.push_back( w );
	image_heights.push_back( h );

	// Add this index to our list of valid resolutions
	resolution_ids.push_back( count+1 );
      }

    }

    // Check whether this is in fact a stack from an image too small to have SubIFD resolutions
    if( (image_widths.size() > 1) && (image_widths[0] == image_widths[1]) && (image_heights[0] == image_heights[1]) ){
      loadStackInfo();
      if( stack.size() > 0 ){
	// Remove duplicate sizes
	image_widths.resize(1);
	image_heights.resize(1);
	tile_widths.resize(1);
	tile_heights.resize(1);
	count = 0;
      }
    }
  }


  // Total number of available resolutions
  numResolutions = image_widths.size();


  // Reset the TIFF directory to where it was
  if( !TIFFSetDirectory( tiff, current_dir ) ) throw file_error( "TPTImage :: TIFFSetDirectory() failed" );


  // Handle various colour spaces
  if( colour == PHOTOMETRIC_CIELAB ) colorspace = ColorSpace::CIELAB;
  else if( colour == PHOTOMETRIC_MINISBLACK || colour == PHOTOMETRIC_MINISWHITE ){
    colorspace = (bpc==1)? ColorSpace::BINARY : ColorSpace::GREYSCALE;
  }
  else if( colour == PHOTOMETRIC_PALETTE ){
    // Watch out for colourmapped images. These are stored as 1 sample per pixel,
    // but are decoded to 3 channels by libtiff, so declare them as sRGB
    colorspace = ColorSpace::sRGB;
    channels = 3;
  }
  else if( colour == PHOTOMETRIC_YCBCR ){
    // JPEG encoded tiles can be subsampled YCbCr encoded. Ask to decode these to RGB
    TIFFSetField( tiff, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB );
    colorspace = ColorSpace::sRGB;
  }
  else colorspace = ColorSpace::sRGB;


  // Get the max and min values for our data (important for float data)
  // First initialize default values to zero in case
  double *default_min = new double[channels];
  double *default_max = new double[channels];
  for( unsigned int k=0; k<channels; k++ ){
    default_min[k] = 0.0;
    default_max[k] = 0.0;
  }

  // These max and min values can either be single values per image, or as from libtiff > 4.0.2
  // per channel (see: http://www.asmail.be/msg0055458208.html)
#ifdef TIFFTAG_PERSAMPLE

  TIFFSetField( tiff, TIFFTAG_PERSAMPLE, PERSAMPLE_MULTI ); // Need to activate per sample mode
  TIFFGetField( tiff, TIFFTAG_SMINSAMPLEVALUE, &sminvalue );
  TIFFGetField( tiff, TIFFTAG_SMAXSAMPLEVALUE, &smaxvalue );

  if( !sminvalue ) sminvalue = default_min;
  if( !smaxvalue ) smaxvalue = default_max;

#else
  // Set defaults
  sminvalue = default_min;
  smaxvalue = default_max;

  // Add the single min/max header value to each channel if tag exists
  double minmax;
  if( TIFFGetField( tiff, TIFFTAG_SMINSAMPLEVALUE, &minmax ) == 1 ){
    for( unsigned int k=0; k<channels; k++ ) sminvalue[k] = minmax;
  }
  if( TIFFGetField( tiff, TIFFTAG_SMAXSAMPLEVALUE, &minmax ) == 1 ){
    for( unsigned int k=0; k<channels; k++ ) smaxvalue[k] = minmax;
  }
#endif

  // Make sure our min and max arrays are empty
  min.clear();
  max.clear();

  for( unsigned int i=0; i<channels; i++ ){
    // Set our max to the full bit range if max not set in header. Take into account that bpc < 8 are
    // converted to 8 bit and bpc between 9 and 16 are converted to 16 bit
    if( smaxvalue[i] == 0 ){
      if( bpc <= 8 ) smaxvalue[i] = 255.0;
      else if( bpc > 8 && bpc <= 16 && sampleType == SampleType::FIXEDPOINT ) smaxvalue[i] = 65535.0;
      else if( bpc == 32 && sampleType == SampleType::FIXEDPOINT ) smaxvalue[i] = 4294967295.0;
      else if( sampleType == SampleType::FLOATINGPOINT ) smaxvalue[i] = 1.0;  // Set dummy value for float
    }
    min.push_back( (float)sminvalue[i] );
    max.push_back( (float)smaxvalue[i] );
  }
  // Don't forget to delete our allocated arrays
  delete[] default_min;
  delete[] default_max;

  // Also get some basic metadata
  if( TIFFGetField( tiff, TIFFTAG_ARTIST, &tmp ) ) metadata.insert( {"creator",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_COPYRIGHT, &tmp ) ) metadata.insert( {"rights",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_DATETIME, &tmp ) ) metadata.insert( {"date",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_IMAGEDESCRIPTION, &tmp ) ) metadata.insert( {"description",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_DOCUMENTNAME, &tmp ) ) metadata.insert( {"title",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_PAGENAME, &tmp ) ) metadata.insert( {"pagename",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_SOFTWARE, &tmp ) ) metadata.insert( {"software",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_MAKE, &tmp ) ) metadata.insert( {"make",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_MODEL, &tmp ) ) metadata.insert( {"model",tmp} );
  if( TIFFGetField( tiff, TIFFTAG_XMLPACKET, &count, &tmp ) ) metadata.insert( {"xmp",string(tmp,count)} );
  if( TIFFGetField( tiff, TIFFTAG_ICCPROFILE, &count, &tmp ) ) metadata.insert( {"icc",string(tmp,count)} );
  if( TIFFGetField( tiff, TIFFTAG_STONITS, &scale ) ){
    char buffer[32];
    snprintf( buffer, sizeof(buffer), "%g", scale );
    metadata.insert( {"scale",buffer} );
  }

  // Load our EXIF tags
  loadEXIFMetadata();
}



void TPTImage::loadEXIFMetadata()
{
  metadata.erase( "exif" );

  uint64_t exif_offset = 0;
  uint64_t gps_offset = 0;
  uint64_t saved_offset = 0;

  try {
    const int has_exif = TIFFGetField( tiff, TIFFTAG_EXIFIFD, &exif_offset );
    const int has_gps = TIFFGetField( tiff, TIFFTAG_GPSIFD, &gps_offset );
    if( ( has_exif != 1 || exif_offset == 0 ) &&
        ( has_gps != 1 || gps_offset == 0 ) ) return;

    saved_offset = TIFFCurrentDirOffset( tiff );

    vector<unsigned char> exif_data;
    if( exif::extract( tiff, exif_data, exif_offset, gps_offset ) && !exif_data.empty() ){
      metadata.insert( {"exif", string((const char*)exif_data.data(), exif_data.size())} );
      if( IIPImage::logging ){
        logfile << "TPTImage :: EXIF metadata: " << exif_data.size() << " bytes" << endl;
      }
    }

    restoreExifDirectory( tiff, saved_offset );
  }
  catch( const std::exception& error ){
    logfile << "TPTImage :: EXIF extraction failed: " << error.what() << endl;
    restoreExifDirectory( tiff, saved_offset );
  }
}



void TPTImage::closeImage()
{
  if( tiff != NULL ){
    TIFFClose( tiff );
    tiff = NULL;
    subifds.clear();
  }
}



RawTile TPTImage::getTile( int x, int y, unsigned int res, int layers, unsigned int tile, ImageEncoding requested_encoding )
{
  uint32_t im_width, im_height, tw, th, ntlx, ntly;
  uint32_t rem_x, rem_y;
  uint16_t colour, planar, compression;
  string filename;


  // Check the resolution exists
  if( res >= numResolutions ){
    ostringstream error;
    error << "TPTImage :: Asked for non-existent resolution: " << res;
    throw file_error( error.str() );
  }


  // If we are currently working on a different sequence number, then
  //  close and reload the image.
  if( stack.empty() && ( (currentX != x) || (currentY != y) ) ){
    closeImage();
  }


  // Open the TIFF if it's not already open
  if( !tiff ){
    filename = getFileName( x, y );
    if( ( tiff = TIFFOpen( filename.c_str(), mode ) ) == NULL ){
      throw file_error( "TPTImage :: TIFFOpen() failed for:" + filename );
    }
  }


  // Reload our image information in case the tile size etc is different - no need to do this for image stacks
  if( stack.empty() && ( (currentX != x) || (currentY != y) ) ){
    loadImageInfo( x, y );
  }


  // The IIP protocol defines the first resolution as the smallest, so we need to invert
  //  the requested resolution as our TIFF images are stored with the largest resolution first
  int vipsres = ( numResolutions - 1 ) - res;


  // Check in which directory we currently are
  tdir_t cd = TIFFCurrentDirectory( tiff );

  // Handle SubIFD-based resolution levels
  if( pyramid == SUBIFD ){

    // For a file sequence x selects the file, not a directory within it
    const int parent = (isSingleFile() || !stack.empty()) ? x : 0;

    // Reload our SubIFD list when changing the parent IFD
    if( subifds.empty() || parent != (int)subifd_ifd ){
      if( !TIFFSetDirectory( tiff, parent ) ){
	subifds.clear();
	ostringstream error;
	error << "TPTImage :: TIFFSetDirectory() failed for stack " << parent;
	throw file_error( error.str() );
      }
      loadSubIFDs();
      subifd_ifd = parent;
    }

    // Check that the selected image has the requested sub-resolution
    if( vipsres > 0 && (vipsres >= (int)subifds.size() || subifds[vipsres] == 0) ){
      ostringstream error;
      error << "TPTImage :: Missing SubIFD for resolution " << vipsres << " in IFD " << parent;
      throw file_error( error.str() );
    }

    // Compare offsets as directory numbers do not uniquely identify SubIFDs
    if( !subifds.empty() && TIFFCurrentDirOffset( tiff ) != subifds[vipsres] &&
        (vipsres == 0 ? !TIFFSetDirectory( tiff, parent ) : !TIFFSetSubDirectory( tiff, subifds[vipsres] )) ){
      ostringstream error;
      error << "TPTImage :: TIFF directory selection failed for offset " << subifds[vipsres];
      subifds.clear();
      throw file_error( error.str() );
    }
  }
  // If TIFF pyramid is a "classic" image pyramid with sub-resolutions within successive IFDs, just move to the appropriate directory
  else {
    if( vipsres != (int)cd ){
      if( !TIFFSetDirectory( tiff, resolution_ids[vipsres] ) ){
	ostringstream error;
	error << "TPTImage :: TIFFSetDirectory() failed for resolution " << vipsres;
	throw file_error( error.str() );
      }
    }
  }


  // Check that a valid tile number was given
  if( tile >= TIFFNumberOfTiles( tiff ) ) {
    ostringstream tile_no;
    tile_no << "TPTImage :: Asked for non-existent tile: " << tile;
    throw file_error( tile_no.str() );
  }


  // Get the size of this tile, the size of the current resolution,
  //   the number of samples and the colorspace.
  //  TIFFGetField( tiff, TIFFTAG_TILEWIDTH, &tw );
  //  TIFFGetField( tiff, TIFFTAG_TILELENGTH, &th );
  TIFFGetField( tiff, TIFFTAG_IMAGEWIDTH, &im_width );
  TIFFGetField( tiff, TIFFTAG_IMAGELENGTH, &im_height );
  TIFFGetField( tiff, TIFFTAG_PHOTOMETRIC, &colour );
  TIFFGetField( tiff, TIFFTAG_SAMPLESPERPIXEL, &channels );
  TIFFGetField( tiff, TIFFTAG_BITSPERSAMPLE, &bpc );
  TIFFGetField( tiff, TIFFTAG_PLANARCONFIG, &planar );
  TIFFGetField( tiff, TIFFTAG_COMPRESSION, &compression );

  // Get tile size for this resolution - make sure it is tiled
  tw = tile_widths[vipsres];
  th = tile_heights[vipsres];

  if( (tw == 0) || (th == 0) ){
    throw file_error( "TPTImage :: Requested resolution is not tiled" );
  }

  // Total number of pixels in tile
  size_t np = (size_t)tw * (size_t)th;

  // Get the width and height for last row and column tiles
  rem_x = im_width % tw;
  rem_y = im_height % th;


  // Calculate the number of tiles in each direction
  ntlx = (im_width / tw) + (rem_x == 0 ? 0 : 1);
  ntly = (im_height / th) + (rem_y == 0 ? 0 : 1);


  // Alter the tile size if it's in the last column
  if( ( tile % ntlx == ntlx - 1 ) && ( rem_x != 0 ) ) {
    tw = rem_x;
  }


  // Alter the tile size if it's in the bottom row
  if( ( tile / ntlx == ntly - 1 ) && rem_y != 0 ) {
    th = rem_y;
  }


  // Handle various colour spaces
  if( colour == PHOTOMETRIC_CIELAB ) colorspace = ColorSpace::CIELAB;
  else if( colour == PHOTOMETRIC_MINISBLACK || colour == PHOTOMETRIC_MINISWHITE ){
    colorspace = (bpc==1)? ColorSpace::BINARY : ColorSpace::GREYSCALE;
  }
  else if( colour == PHOTOMETRIC_PALETTE ){
    // Watch out for colourmapped images. There are stored as 1 sample per pixel,
    // but are decoded to 3 channels by libtiff, so declare them as sRGB
    colorspace = ColorSpace::GREYSCALE;
    channels = 1;
  }
  else if( colour == PHOTOMETRIC_YCBCR ){
    // JPEG encoded tiles can be subsampled YCbCr encoded. Ask to decode these to RGB
    TIFFSetField( tiff, TIFFTAG_JPEGCOLORMODE, JPEGCOLORMODE_RGB );
    colorspace = ColorSpace::sRGB;
  }
  else colorspace = ColorSpace::sRGB;


  // Initialize our RawTile object
  RawTile rawtile( tile, res, x, y, tile_widths[vipsres], tile_heights[vipsres], channels, bpc );
  rawtile.filename = getImagePath();
  rawtile.timestamp = timestamp;
  rawtile.sampleType = sampleType;


  // If codec pass-through is disabled or the tile needs reprocessing (cropping or change of bit depth),
  //  make sure we decode the tile to raw pixel format
  if( (IIPImage::codec_passthrough == false) ||
      (tw != tile_widths[vipsres] || th != tile_heights[vipsres]) ||
      (colour == PHOTOMETRIC_CIELAB) ||
      (bpc==1 && channels==1) ){
    requested_encoding = ImageEncoding::RAW;
  }


  // JPEG table data (required for pass-through decoding)
  unsigned char* jpeg_tables = NULL;
  uint32_t jpeg_tables_size = 0;


  // Verify JPEGTables tag exists and is valid  - otherwise fall back gracefully to RAW decoding
  if( requested_encoding == ImageEncoding::JPEG && compression == COMPRESSION_JPEG ){
    if( (TIFFGetField( tiff, TIFFTAG_JPEGTABLES, &jpeg_tables_size, &jpeg_tables ) == 0) || (jpeg_tables_size < 8) ||
	(jpeg_tables[0] != 0xFF || jpeg_tables[1] != 0xD8) ||
	(jpeg_tables[jpeg_tables_size-2] != 0xFF || jpeg_tables[jpeg_tables_size-1] != 0xD9) ){
      if( IIPImage::logging ) logfile << "TPTImage :: Missing or invalid JPEGTABLES tag: tile decoded to RAW" << endl;
      requested_encoding = ImageEncoding::RAW;
    }
  }


  // Calculate maximum amount of memory required for the tile when decoded as raw pixels values
  tsize_t bytes = TIFFTileSize( tiff );


  // Validate the decoded tile size against the geometry expected for this resolution
  const unsigned int raw_channels = (planar == PLANARCONFIG_SEPARATE) ? 1 : channels;
  const uint64_t row_bits = (uint64_t)tile_widths[vipsres] * raw_channels * bpc;
  const uint64_t row_bytes = ( row_bits + 7 ) / 8;
  if( bytes <= 0 || (uint64_t)bytes > std::numeric_limits<uint32_t>::max() ||
      row_bytes == 0 || (uint64_t)tile_heights[vipsres] > (uint64_t)bytes / row_bytes ){
    throw file_error( "TPTImage :: Tile byte size does not match image parameters for " + getFileName( x, y ) );
  }


  // If we are in pass-through mode, we need to know the exact number of bytes the tile
  // takes up as this may sometimes be larger than the raw data size
  if( ( requested_encoding == ImageEncoding::JPEG && compression == COMPRESSION_JPEG )
#ifdef HAVE_WEBP
      || ( requested_encoding == ImageEncoding::WEBP && compression == COMPRESSION_WEBP )
#endif
      ){
    // Get actual number of bytes for this specific tile from the TILEBYTECOUNTS tag
    // which returns an array of all tile sizes in current IFD
    uint64_t *bytecounts;
    if( !TIFFGetField( tiff, TIFFTAG_TILEBYTECOUNTS, &bytecounts ) ){
      ostringstream error;
      error << "TPTImage :: Unable to get byte count for tile " << tile;
      throw file_error( error.str() );
    }
    // Make sure our tile contains a minimum number of bytes nor too many
    if( bytecounts[tile] < 4 || bytecounts[tile] > std::numeric_limits<uint32_t>::max() ){
      throw file_error( "TPTImage :: Invalid byte count for tile " + std::to_string(tile) + " in " + getFileName( x, y ) );
    }
    bytes = bytecounts[tile];
    if( IIPImage::logging ) logfile << "TPTImage :: Byte count for compressed tile: " << bytes << endl;
  }


  // Get raw pre-encoded tile if our request matches the tile encoding - only currently makes sense for JPEG and WEBP
  if( requested_encoding == ImageEncoding::JPEG && compression == COMPRESSION_JPEG ){

    /* TIFF JPEG uses the JPEGTABLES field to store quantization and Huffman tables with image data stored
       separately in each tile.
       The JPEGTABLES tag data begins with a JPEG SOI marker (0XFF,0xD8), followed by the tables themselves
       and ending with an EOI marker (0xFF,0xD9).
       The tile data consists of image data preceeded by an SOI marker.
       To reconstruct a full JPEG image, the table and tile data need to be concatenated, but with the final
       EOI marker from the table tag and the initial SOI marker from the tile data removed
    */

    const unsigned char* marker = NULL;
    size_t marker_size = 0;

    // Check for existing marker
    bool has_marker = ( jpeg_tables[2] == 0xFF && ( jpeg_tables[3] == 0xE0 || jpeg_tables[3] == 0xEE ) );

    // The reconstructed JPEG streams are abbreviated and usually contain no leading JFIF or Adobe APP14 marker.
    // Add appropriate marker if not already present in the tables - decoders assume YCbCr, so RGB images can be mis-interpreted
    if( !has_marker ){
      if( ( channels == 3 && colour == PHOTOMETRIC_RGB ) || ( channels == 4 && colour == PHOTOMETRIC_SEPARATED ) ){
	// Adobe APP14 marker with transform 0: RGB for 3 components, CMYK for 4 components.
	static const unsigned char adobe_marker[16] = {0xFF,0xEE, 0x00,0x0E, 'A','d','o','b','e', 0x00,0x64, 0x00,0x00, 0x00,0x00, 0x00};
	marker = adobe_marker;
	marker_size = sizeof(adobe_marker);
      }
      else if( channels == 1 || channels == 3 ){
	// Bare JFIF APP0 marker with no resolution information
	static const unsigned char jfif_marker[18] = {0xFF,0xE0, 0x00,0x10, 'J','F','I','F', 0x00, 0x01,0x02, 0x00, 0x00,0x01, 0x00,0x01, 0x00,0x00};
	marker = jfif_marker;
	marker_size = sizeof(jfif_marker);
      }
    }

    // Add an identifying comment marker if the JPEG stream had no leading JFIF or APP14 marker
    static const char com_comment[] = "iipsrv/" VERSION;
    const unsigned int clen = sizeof(com_comment) - 1;   // (string is a compile-time constant, so sizeof() can be used)
    const size_t com_size = marker ? (4 + clen) : 0;

    // Allocate enough space for SOI + colorspace marker + comment + compressed tile data + JPEG tables
    rawtile.allocate( 2 + marker_size + com_size + bytes + jpeg_tables_size - 6 );

    // Copy the SOI marker from the JPEGTABLES tag, followed by our colorspace marker, the comment and
    // the tables themselves - ignoring the final 2 byte EOI marker from the JPEGTABLES tag
    memcpy( rawtile.data, jpeg_tables, 2 );
    if( marker ) memcpy( &((unsigned char*)rawtile.data)[2], marker, marker_size );

    // Write comment marker
    if( com_size > 0 ){
      unsigned char* com = &((unsigned char*)rawtile.data)[2 + marker_size];
      com[0]=0xFF;
      com[1]=0xFE;
      com[2]=(unsigned char)(((2 + clen) >> 8) & 0xFF);
      com[3]=(unsigned char)((2 + clen) & 0xFF);
      memcpy( &com[4], com_comment, clen );
    }

    // Copy JPEG tables
    memcpy( &((unsigned char*)rawtile.data)[2 + marker_size + com_size], &((unsigned char*)jpeg_tables)[2], jpeg_tables_size - 4 );

    // Note starting position before we add image data - rewind by extra 2 bytes as we want to temporarily
    // overwrite the end of the table data with the SOI which preceeds the image data in the tile stream
    tsize_t pos = 2 + marker_size + com_size + jpeg_tables_size - 6;

    tsize_t length = TIFFReadRawTile( tiff, (ttile_t) tile, (tdata_t) &(((unsigned char*)rawtile.data)[pos]), bytes );
    if( length == -1 ){
      throw file_error( "TPTImage :: TIFFReadRawTile() failed for JPEG-encoded tile for " + getFileName( x, y ) );
    }
    // Check for valid leading SOI marker and ensure no out-of-bounds read at the end of the table
    if( length < 4 || ((unsigned char*)rawtile.data)[pos] != 0xFF || ((unsigned char*)rawtile.data)[pos+1] != 0xD8 ){
      throw file_error( "TPTImage :: Invalid JPEG tile data for " + getFileName( x, y ) );
    }

    // Overwrite superfluous SOI marker from tile with end of JPEG tables
    ((unsigned char*)rawtile.data)[pos]   = jpeg_tables[jpeg_tables_size-4];
    ((unsigned char*)rawtile.data)[pos+1] = jpeg_tables[jpeg_tables_size-3];
    
    rawtile.dataLength = pos + length;
    rawtile.compressionType = ImageEncoding::JPEG;
  }

#ifdef COMPRESSION_WEBP
  else if( requested_encoding == ImageEncoding::WEBP && compression == COMPRESSION_WEBP ){

    // Allocate buffer
    rawtile.allocate( bytes );

    // Copy compressed tile directly into buffer
    tsize_t length = TIFFReadRawTile( tiff, (ttile_t) tile, (tdata_t) rawtile.data, bytes );
    if( length == -1 ){
      throw file_error( "TPTImage :: TIFFReadRawTile() failed for WebP-encoded tile for " + getFileName( x, y ) );
    }
    rawtile.dataLength = length;
    rawtile.compressionType = ImageEncoding::WEBP;
  }
#endif

  // Decode the tile into raw pixel data - dump data directly into RawTile buffer
  else{

    // Allocate buffer
    rawtile.allocate( bytes );

    // Copy decoded tile into buffer as raw pixel values
    tsize_t length = TIFFReadEncodedTile( tiff, (ttile_t) tile, (tdata_t) rawtile.data, bytes );
    if( length == -1 ){
      throw file_error( "TPTImage :: TIFFReadEncodedTile() failed for " + getFileName( x, y ) );
    }
    tsize_t min_bytes = (((tsize_t)tw * raw_channels * bpc + 7) / 8) * th;
    if( length < min_bytes ){
      throw file_error( "TPTImage :: TIFFReadEncodedTile() read too few bytes for " + getFileName( x, y ) );
    }
    rawtile.dataLength = (uint32_t) length;
    rawtile.compressionType = ImageEncoding::RAW;
  }


  // For non-interleaved channels (separate image planes), each color channel is stored as a separate image, which is stored consecutively.
  // A color image will, therefore, have 3x the number of tiles. For now just handle the first plane and classify the image as greyscale.
  if( channels > 1 && planar == PLANARCONFIG_SEPARATE ){
    if( IIPImage::logging ) logfile << "TPTImage :: Image contains separate image planes: extracting first plane only" << endl;
    rawtile.channels = 1;
  }

  // Pad 1 bit 1 channel bilevel images to 8 bits for output
  if( bpc==1 && channels==1 ){

    // Pixel index
    unsigned int n = 0;

    // Calculate number of bytes used - round integer up efficiently
    unsigned int nbytes = (np + 7) / 8;
    unsigned char *buffer = new unsigned char[np];

    // Take into account photometric interpretation:
    //   0: white is zero, 1: black is zero
    unsigned char min = (unsigned char) 0;
    unsigned char max = (unsigned char) 255;
    if( colour == 0 ){
      min = (unsigned char) 255; max = (unsigned char) 0;
    }

    // Unpack each raw byte into 8 8-bit pixels
    for( unsigned int i=0; i<nbytes; i++ ){
      unsigned char t = ((unsigned char*)rawtile.data)[i];
      // Count backwards as TIFF is usually MSB2LSB - constrain n as there may be padding in the final byte
      for( int k=7; k>=0 && n < np; k-- ){
	// Set values depending on whether bit is set
	buffer[n++] = (t & (1 << k)) ? max : min;
      }
    }

    // Free old data buffer and assign pointer to new data
    rawtile.deallocate( rawtile.data );
    rawtile.data = buffer;
    rawtile.capacity = np;
    rawtile.dataLength = n;
    rawtile.bpc = 8;
  }

  // Pad 2 bit, 4 bit and 6 bit images to 8 bits for output
  else if( bpc == 2 || bpc == 4 || bpc == 6 ){

    // Allocate new buffer for 8 bit output
    unsigned char *buffer = new unsigned char[np*channels];

    // Tile sizes for raw buffer - these are always padded to the full tile size
    unsigned int ttw = tile_widths[vipsres];
    unsigned int tth = tile_heights[vipsres];

    // TIFF rows are byte-aligned. Calculate how many bytes per row in the 4-bit source. Each sample is half a byte.
    unsigned int samples_per_row = ttw * channels;

    unsigned int bytes_per_row = 0;
    if( bpc == 2 ) bytes_per_row = (samples_per_row + 3) / 4;
    else if( bpc == 4 ) bytes_per_row = (samples_per_row + 1) / 2;
    else bytes_per_row = (samples_per_row * 6 + 7) / 8;

    // Loop through each line of pixels
    for( unsigned int j = 0; j < tth; j++ ){
      for( unsigned int i = 0; i < samples_per_row; i++ ){

	unsigned char value = 0;

	// Index in the source buffer
	unsigned int idx = 0;

	// Index in the destination buffer
	int odx = (j * samples_per_row) + i;

	// Handle each bit depth separately
	if( bpc == 2 ){
	  // Shift depends on pixel position in the byte (Big-Endian/TIFF standard)
	  // Pixel 0 is top 2 bits, Pixel 3 is bottom 2 bits
	  int bit_shift = 6 - ((i % 4) * 2);
	  idx = (j * bytes_per_row) + (i / 4);

	  value = (((unsigned char*)rawtile.data)[idx] >> bit_shift) & 0x03;

	  // Scale to 8 bit range using a 0x55 multiplier
	  buffer[odx] = value * 85;
	}

	else if( bpc == 4 ){
	  // Byte index in the source buffer: (row offset) + (sample offset / 2)
	  idx = (j * bytes_per_row) + (i / 2);

	  // Extract our 4 bit value - depends on whether it's on the high or low nibble
	  if ( i % 2 == 0 ) value = (((unsigned char*)rawtile.data)[idx] >> 4) & 0x0F; // High nibble = first pixel
	  else value = ((unsigned char*)rawtile.data)[idx] & 0x0F;                     // Low nibble = second pixel

	  // Scale to 8-bit
	  buffer[odx] =  (value << 4) | value;
	}

	else if( bpc == 6 ){
	  unsigned int bit_start = i * 6;
	  unsigned int bit_offset = bit_start % 8;
	  idx = (j * bytes_per_row) + (bit_start / 8);

	  // We only need 2 bytes to extract 6 bits, but only read the second byte if it exists within buffer
	  unsigned short chunk = (((unsigned char*)rawtile.data)[idx] << 8);
	  if( idx + 1 < rawtile.dataLength ){
	    chunk |= ((unsigned char*)rawtile.data)[idx + 1];
	  }
	  // Align and mask
	  value = (chunk >> (16 - 6 - bit_offset)) & 0x3F;

	  // Scale to 8 bit range
	  buffer[odx] = (value << 2) | (value >> 4);
	}

	// Invert our 8 bit pixel if necessary
	if( colour == PHOTOMETRIC_MINISWHITE ) buffer[odx] = ~buffer[odx];
      }
    }

    // Free old data buffer and assign pointer to new data
    rawtile.deallocate( rawtile.data );
    rawtile.data = buffer;
    rawtile.capacity = np * channels;
    rawtile.dataLength = rawtile.capacity;
    rawtile.bpc = 8;
  }


  // Pad 10 bit, 12 bit or 14 bit images to 16 bits for output
  else if( bpc == 10 || bpc == 12 || bpc == 14 ){

    // Allocate new buffer for 16 bit output
    unsigned short *buffer = new unsigned short[np*channels];

    // Tile sizes for raw buffer - these are always padded to the full tile size
    unsigned int ttw = tile_widths[vipsres];
    unsigned int tth = tile_heights[vipsres];
    unsigned int samples_per_row = ttw * channels;

    // TIFF rows are byte-aligned. Calculate how many bytes per row
    unsigned int bytes_per_row = (samples_per_row * bpc + 7) / 8;

    // Loop through each line of pixels
    for( unsigned int j = 0; j < tth; j++ ){
      for( unsigned int i = 0; i < samples_per_row; i++ ){

	unsigned short value = 0;
	unsigned int idx = 0;

	// Index in the output buffer
	int odx = (j * samples_per_row) + i;

	// Both 10 and 14 bit require a chunk method
	// 10 bit layout: [AAAA AAAA] [AABB BBBB] [BBBB CCCC] [CCCC CCDD] [DDDD DDDD]
	if( bpc == 10 || bpc == 14 ){

	  // Mask depends on bit depth
	  int mask = (bpc == 10) ? 0x3FF : 0x3FFF;

	  int bit_start = i * bpc;
	  unsigned int idx = (j * bytes_per_row) + (bit_start / 8);
	  int offset = bit_start % 8;

	  // Read 3 bytes into a 32-bit chunk, but only read the second or third byte if it exists within buffer 
	  unsigned int chunk = (((unsigned char*)rawtile.data)[idx] << 16);
	  if( idx + 1 < rawtile.dataLength ) chunk |= (((unsigned char*)rawtile.data)[idx + 1] << 8);
	  if( idx + 2 < rawtile.dataLength ) chunk |= (((unsigned char*)rawtile.data)[idx + 2]);

	  // Extract value
	  value = (chunk >> (24 - bpc - offset)) & mask;

	  // Scale to 16-bit
	  if (bpc == 10) buffer[odx] = (value << 6) | (value >> 4);
	  else           buffer[odx] = (value << 2) | (value >> 12);
	}

	else if( bpc == 12 ){

	  // Byte index in the source buffer: every 2 samples start at a new 3-byte boundary
	  unsigned int idx = (j * bytes_per_row) + ((i * 3) / 2);

	  // Extract our 12 bit value - depends on whether it's on the high or low nibble
	  // 12 bit layout: [AAAA AAAA] [AAAA BBBB] [BBBB BBBB]
	  unsigned short value;
	  if( i % 2 == 0 ){
	    // Even sample: Byte 0 and the High nibble of Byte 1
	    value = (((unsigned char*)rawtile.data)[idx] << 4) | (((unsigned char*)rawtile.data)[idx + 1] >> 4);
	  }
	  else{
	    // Odd sample: Low nibble of Byte 0 and Byte 1
	    value = ((((unsigned char*)rawtile.data)[idx] & 0x0F) << 8) | ((unsigned char*)rawtile.data)[idx + 1];
	  }

	  // Scale to 16-bit
	  buffer[odx] = (value << 4) | (value >> 8);
	}

	// Invert our 16 bit pixel if necessary
	if( colour == PHOTOMETRIC_MINISWHITE ) buffer[odx] = ~buffer[odx];
      }
    }

    // Free old data buffer and assign pointer to new data
    rawtile.deallocate( rawtile.data );
    rawtile.data = buffer;
    rawtile.capacity = np * channels * 2;  // Capacity is number of bytes, so multiply by 2
    rawtile.dataLength = rawtile.capacity;
    rawtile.bpc = 16;
  }


  // Convert 16-bit floating point samples to 32 bit floats for output
  else if( bpc == 16 && sampleType == SampleType::FLOATINGPOINT ){

    // Tile sizes for raw buffer - these are always padded to the full tile size
    unsigned int ttw = tile_widths[vipsres];
    unsigned int tth = tile_heights[vipsres];
    size_t nsamples = (size_t) ttw * tth * rawtile.channels;

    float *buffer = new float[nsamples];
    const uint16_t *src = (const uint16_t*) rawtile.data;

    for( size_t i = 0; i < nsamples; i++ ){
      buffer[i] = halfToFloat( src[i] );
    }

    // Free old data buffer and assign pointer to new data
    rawtile.deallocate( rawtile.data );
    rawtile.data = buffer;
    rawtile.sampleType = SampleType::FLOATINGPOINT;
    rawtile.bpc = 32;
    rawtile.capacity = (uint32_t)( nsamples * sizeof(float) );
    rawtile.dataLength = rawtile.capacity;
  }


  // Crop our tile if necessary
  if( tw != tile_widths[vipsres] || th != tile_heights[vipsres] ) rawtile.crop( tw, th );

  return rawtile;

}



// Load any list of SubIFDs linked to this IFD
void TPTImage::loadSubIFDs()
{
  uint16_t n_subifd;
  toff_t *subifd;
  subifds.clear();
  if( TIFFGetField( tiff, TIFFTAG_SUBIFD, &n_subifd, &subifd ) == 1 ){
    if( n_subifd > 0 ){
      subifds.push_back( TIFFCurrentDirOffset( tiff ) );
      for( int n = 0; n<n_subifd; n++ ) subifds.push_back( subifd[n] );
    }
  }
}



// Load name and scale metadata for image stacks
void TPTImage::loadStackInfo()
{
  double scale;
  const char *tmp = NULL;

  // Reset to first TIFF directory
  if( !TIFFSetDirectory( tiff, 0 ) ) throw file_error( "TPTImage :: TIFFSetDirectory() failed" );

  // Start from 1 as horizontalAnglesList is initialized with 0 by default
  int n = 1;

  // Loop through our IFDs and get the name and scaling factor for each
  do {
    uint32_t stype;

    // Stack layers should really be in multi-page type sub file types
    if( (TIFFGetField( tiff, TIFFTAG_SUBFILETYPE, &stype ) == 1) && (stype == 0x02) ){
      Stack s;
      horizontalAnglesList.push_back(n++);
      if( TIFFGetField( tiff, TIFFTAG_DOCUMENTNAME, &tmp ) ) s.name = string(tmp);
      if( TIFFGetField( tiff, TIFFTAG_STONITS, &scale ) ) s.scale = (float) scale;
      stack.push_back( std::move(s) );
    }
  } while( TIFFReadDirectory(tiff) );

  // Need to remove last item from stack list
  if( horizontalAnglesList.size() > 1 ) horizontalAnglesList.pop_back();
}
