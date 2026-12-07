/*
    IIPImage Server - Member functions for Watermark.h

    Development supported by Moravian Library in Brno (Moravska zemska
    knihovna v Brne, http://www.mzk.cz/) R&D grant MK00009494301 & Old
    Maps Online (http://www.oldmapsonline.org/) from the Ministry of
    Culture of the Czech Republic.


    Copyright (C) 2010-2026 Ruven Pillay.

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


#include "Watermark.h"
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <type_traits>
#include <tiff.h>
#include <tiffio.h>




namespace {

  template<typename T>
  void apply_typed( T* data, unsigned int width, unsigned int height, unsigned int channels,
		    const unsigned char* watermark,
		    unsigned int watermark_width, unsigned int watermark_height, unsigned int watermark_channels,
		    float probability, unsigned int block, T scale, T maxval )
  {
    /* Calculate the size of the blocks into which we paste the watermark and the number of blocks horizontally and vertically.
       For tile requests we define the block as being the whole image and, thus, apply a single watermark.
       For larger regions, we divide the image into blocks and allow multiple watermarks to be placed, one within each block
    */
    unsigned int ntlx = 1;
    unsigned int ntly = 1;
    unsigned int tile_width = width;
    unsigned int tile_height = height;
    unsigned int rem_x = 0;
    unsigned int rem_y = 0;

    // If block has been defined and our image is larger than the block size, apply multiple watermarks, each randomly placed within a block
    if( (block > 0) && (width > block || height > block) ){
      tile_width = block;
      tile_height = block;
      rem_x = width % tile_width;
      ntlx = (width / tile_width) + (rem_x == 0 ? 0 : 1);
      rem_y = height % tile_height;
      ntly = (height / tile_height) + (rem_y == 0 ? 0 : 1);
    }

    const unsigned int watermark_channel = (channels >= 3) ? 0 : 1;
    typedef typename std::conditional<std::is_floating_point<T>::value, T, uint64_t>::type SumType;

    // Loop through each block
    for( unsigned int ty=0; ty<ntly; ty++ ){
      for( unsigned int tx=0; tx<ntlx; tx++ ){

	// Get random number as a float between 0 and 1
	float random = rand() / (float)RAND_MAX;

	// Only apply if our random number is less than our given probability
	if( random < probability ){

	  // Block width and height
	  unsigned int tw = tile_width;
	  unsigned int th = tile_height;

	  // Update block size if this is last row
	  if( (tx == ntlx - 1) && ( rem_x != 0 ) ) tw = rem_x;
	  if( (ty == ntly - 1) && ( rem_y != 0 ) ) th = rem_y;

	  // Vary watermark position randomly within the block depending on available space
	  unsigned int xoffset = 0;
	  if( tw > watermark_width ){
	    random = rand() / (float)RAND_MAX;
	    xoffset = random * (tw - watermark_width);
	  }

	  unsigned int yoffset = 0;
	  if( th > watermark_height ){
	    random = rand() / (float)RAND_MAX;
	    yoffset = random * (th - watermark_height);
	  }

	  // Limit the area of the watermark to the size of the block
	  unsigned int xlimit = watermark_width;
	  unsigned int ylimit = watermark_height;
	  if( watermark_width > tw ) xlimit = tw;
	  if( watermark_height > th ) ylimit = th;

	  for( unsigned int j=0; j<ylimit; j++ ){
	    const uint64_t out_row = ((uint64_t)ty*tile_height + j + yoffset) * width * channels;
	    const uint64_t wm_row = (uint64_t)j * watermark_width * watermark_channels;
	    const unsigned int out_x = tx*tile_width + xoffset;

	    for( unsigned int i=0; i<xlimit; i++ ){
	      T* out = data + out_row + (uint64_t)(out_x+i) * channels;
	      const unsigned char* wm = watermark + wm_row + (uint64_t)i * watermark_channels;

	      if( channels >= 3 ){
		for( unsigned int k=0; k<3; k++ ){
		  if( std::is_floating_point<T>::value && out[k] != out[k] ) out[k] = (T)0;  // NaN -> no data
		  SumType sum = (SumType)out[k] + (SumType)wm[k] * (SumType)scale;
		  out[k] = (T)( sum > (SumType)maxval ? maxval : sum );
		}
	      }
	      else{
		if( std::is_floating_point<T>::value && out[0] != out[0] ) out[0] = (T)0;  // NaN -> no data
		SumType sum = (SumType)out[0] + (SumType)wm[watermark_channel] * (SumType)scale;
		out[0] = (T)( sum > (SumType)maxval ? maxval : sum );
	      }
	    }
	  }
	}
      }
    }
  }

}



// Load up and initialize our watermark image
void Watermark::init()
{
  if( _image.length() > 0 ){

    TIFF *tiff_watermark;
    if( ( tiff_watermark = TIFFOpen( _image.c_str(), "r" ) ) ){

      TIFFGetField( tiff_watermark, TIFFTAG_IMAGEWIDTH, &_width );
      TIFFGetField( tiff_watermark, TIFFTAG_IMAGELENGTH, &_height );
      TIFFGetField( tiff_watermark, TIFFTAG_BITSPERSAMPLE, &_bpc );

      uint32_t *buffer = new uint32_t[_width*_height];

      if( TIFFReadRGBAImageOriented( tiff_watermark, _width, _height, buffer, ORIENTATION_TOPLEFT ) == 0 ){
	delete[] buffer;
	TIFFClose( tiff_watermark );
	return;
      }

      // Set our number of channels to 3 as TIFFReadRGBAImage always outputs an 8bit colour image
      _channels = 3;

      // Set up the memory storage
      _watermark = new unsigned char[_width*_height*_channels];
      memset( _watermark, 0, (size_t) _width*_height*_channels );

      // Load the data into our buffers
      for( uint32_t i=0; i<_width*_height; i++ ){
	uint32_t rgba = buffer[i];
	unsigned char r,g,b;
	float a;
	// Extract the RGBA values
	r = (unsigned char) TIFFGetR(rgba);
	g = (unsigned char) TIFFGetG(rgba);
	b = (unsigned char) TIFFGetB(rgba);
	a = (float) TIFFGetA(rgba) / 255;
	_watermark[i*3] = r * _opacity * a;
	_watermark[i*3 + 1] = g * _opacity * a;
	_watermark[i*3 + 2] = b * _opacity * a;
      }

      delete[] buffer;
      TIFFClose( tiff_watermark );
      _isSet = true;
    }

  }

}


// Apply the watermark to a buffer of data
void Watermark::apply( void* data, unsigned int width, unsigned int height, unsigned int channels, unsigned int bpc, unsigned int block, bool floating_point )
{
  // Sanity check
  if( (!data) || (!_isSet) || (_probability==0) || (_opacity==0) ) return;
  if( channels == 0 || _channels < 3 ) return;

  if( floating_point ){
    apply_typed<float>( (float*)data, width, height, channels, _watermark, _width, _height, _channels, _probability, block, 1.0f/255.0f, 1.0f );
  }
  else if( bpc == 32 ){
    apply_typed<unsigned int>( (unsigned int*)data, width, height, channels, _watermark, _width, _height, _channels, _probability, block,
			       16843009u, std::numeric_limits<unsigned int>::max() );
  }
  else if( bpc == 16 ){
    apply_typed<unsigned short>( (unsigned short*)data, width, height, channels, _watermark, _width, _height, _channels, _probability, block,
				 257u, std::numeric_limits<unsigned short>::max() );
  }
  else if( bpc == 8 ){
    apply_typed<unsigned char>( (unsigned char*)data, width, height, channels, _watermark, _width, _height, _channels, _probability, block,
				1u, std::numeric_limits<unsigned char>::max() );
  }
}
