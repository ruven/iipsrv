// Image Transform Functions

/*  IIPImage image processing routines

    Copyright (C) 2004-2026 Ruven Pillay.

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

#include <cmath>
#include <algorithm>
#include <numeric>
#include <limits>
#include <type_traits>
#include "Transforms.h"
#include "Transforms_Resample.h"

#if HAVE_EIGEN3
#include <Eigen/Dense>
#include <Eigen/Eigenvalues>
#endif


// Define something similar to C99 std::isfinite if this does not exist
// Need to also check for a direct define as it can be implemented as a macro
#ifndef HAVE_ISFINITE
#ifndef isfinite
#include <limits>
static bool isfinite( float arg )
{
  return arg == arg &&
    arg != std::numeric_limits<float>::infinity() &&
    arg != -std::numeric_limits<float>::infinity();
}
#endif
#endif


/* Dispatch to a templated transform on the tile's sample type.
   Fully explicit so that unexpected depth/type combinations fall
   through rather than being silently cast to the wrong storage type.
 */
#define DISPATCH_TYPED( in, fn, ... )                                        \
  do {                                                                       \
    if( (in).sampleType == SampleType::FLOATINGPOINT && (in).bpc == 32 )     \
      fn<float>( (in), ##__VA_ARGS__ );                                      \
    else if( (in).sampleType == SampleType::FIXEDPOINT && (in).bpc == 32 )   \
      fn<unsigned int>( (in), ##__VA_ARGS__ );                               \
    else if( (in).sampleType == SampleType::FIXEDPOINT && (in).bpc == 16 )   \
      fn<unsigned short>( (in), ##__VA_ARGS__ );                             \
    else if( (in).sampleType == SampleType::FIXEDPOINT && (in).bpc == 8 )    \
      fn<unsigned char>( (in), ##__VA_ARGS__ );                              \
  } while(0)


/* Size threshold for using parallel loops (256x256 pixels)
 */
#define PARALLEL_THRESHOLD 65536


/* D65 temp 6504.
 */
#define D65_X0 95.0470
#define D65_Y0 100.0
#define D65_Z0 108.8827


/* D65 XYZ <-> sRGB conversion matrices
 */
static const float XYZ_sRGB[3][3] = { { 3.2406255, -1.537208, -0.4986286},
				      {-0.9689307,  1.8757561, 0.0415175},
				      { 0.0557101, -0.2040211, 1.0569959} };

static const float sRGB_XYZ[3][3]  = { { 0.4124564,  0.3575761, 0.1804375},
				       { 0.2126729,  0.7151522, 0.0721750},
				       { 0.0193339,  0.1191920, 0.9503041} };


using namespace std;



template <typename T>
static void normalize_typed( const T* src, float* dst, uint64_t np, unsigned int nc,
			       const vector<float>& max, const vector<float>& min )
{
  // Check if all channels share the same min and max (the default for 99.9% of images)
  bool uniform = true;
  for( unsigned int c = 1; c < nc; ++c ){
    if( min[c] != min[0] || max[c] != max[0] ){
	uniform = false;
	break;
    }
  }

  if( uniform ){
    const float min0 = min[0];
    const float diff0 = max[0] - min0;
    // A degenerate (zero or sub-epsilon) range maps every sample to 0, matching
    // histogram(); scaling by 1e30 would blow any off-center sample up to Inf
    const float invdiff0 = fabs(diff0) > 1e-30f ? 1.0f / diff0 : 0.0f;

    // Always process the samples: for floating point input over [0,1] this is
    // an identity pass, but it must still run to sanitize NaN -> 0.0f and
    // +/-Inf -> 0.0f/1.0f, exactly as every other float input is sanitized.

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( np > PARALLEL_THRESHOLD )
#endif
    for( uint64_t n = 0; n < np; ++n ){
	if( std::is_floating_point<T>::value ){
	  const float v = (float)src[n];
	  if( v != v ) dst[n] = 0.0f;                      // NaN -> no data
	  else if( !isfinite(v) ) dst[n] = v > 0.0f ? 1.0f : 0.0f;
	  else dst[n] = (v - min0) * invdiff0;
	}
	else{
	  dst[n] = (src[n] - min0) * invdiff0;
	}
    }
  }
  else{
    // Non-uniform min/max per channel fallback: process pixel-interleaved
    vector<float> invdiff( nc );
    for( unsigned int c = 0; c < nc; ++c ){
	const float diff = max[c] - min[c];
	invdiff[c] = fabs(diff) > 1e-30f ? 1.0f / diff : 0.0f;
    }

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( np > PARALLEL_THRESHOLD )
#endif
    for( uint64_t n = 0; n < np; n += nc ){
	for( unsigned int c = 0; c < nc; ++c ){
	  if( std::is_floating_point<T>::value ){
	    const float v = (float)src[n + c];
	    if( v != v ) dst[n + c] = 0.0f;
	    else if( !isfinite(v) ) dst[n + c] = v > 0.0f ? 1.0f : 0.0f;
	    else dst[n + c] = (v - min[c]) * invdiff[c];
	  }
	  else{
	    dst[n + c] = (src[n + c] - min[c]) * invdiff[c];
	  }
	}
    }
  }
}


// Normalization function
void Transform::normalize( RawTile& in, const vector<float>& max, const vector<float>& min ) {

  // Check input validity
  if( !in.valid() ) return;
  if( min.size() < (size_t)in.channels || max.size() < (size_t)in.channels ) return;

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;
  if( np > (std::numeric_limits<uint32_t>::max() / sizeof(float)) ) return;

  const unsigned int nc = in.channels;

  float *normdata = ( in.bpc == 32 && in.sampleType == SampleType::FLOATINGPOINT ) ? (float*)in.data : new float[np];

  if( in.bpc == 32 && in.sampleType == SampleType::FLOATINGPOINT ){
    normalize_typed( (const float*)in.data, normdata, np, nc, max, min );
  }
  else if( in.bpc == 32 && in.sampleType == SampleType::FIXEDPOINT ){
    normalize_typed( (const unsigned int*)in.data, normdata, np, nc, max, min );
  }
  else if( in.bpc == 16 ){
    normalize_typed( (const unsigned short*)in.data, normdata, np, nc, max, min );
  }
  else{
    // 8-bit or sub-byte images
    normalize_typed( (const unsigned char*)in.data, normdata, np, nc, max, min );
  }

  // Delete our original buffers, unless we already had floats
  if( in.memoryManaged && in.sampleType == SampleType::FIXEDPOINT ){
    in.deallocate( in.data );
  }

  // Assign our buffer
  in.data = normdata;

  // Update metadata. Only update memoryManaged if we have definitely modified data
  if( !(in.bpc == 32 && in.sampleType == SampleType::FLOATINGPOINT) ) in.memoryManaged = true;
  in.bpc = 32;
  in.sampleType = SampleType::FLOATINGPOINT;
  in.capacity = (uint32_t)( np * sizeof(float) );
  in.dataLength = in.capacity;

}



// Hillshading function - input data is a normalized floating-point 3-band normal map
void Transform::shade( RawTile& in, int h_angle, int v_angle ){

  // Check input validity - we need at least 3 bands for our normal map
  if( !in.valid() || in.channels < 3 ) return;

  // Incident light angle. Convert to radians in floating point
  float a = ((float)h_angle * M_PI) / 180.0;

  // We assume a hypotenous of 1.0
  float s_y = cos(a);
  float s_x = sqrt( 1.0 - s_y*s_y );
  if( h_angle > 180 ) s_x = -s_x;

  a = ((float)v_angle * M_PI) / 180.0;
  float s_z = - sin(a);

  float s_norm = sqrt( s_x*s_x + s_y*s_y + s_z*s_z );
  s_x = s_x / s_norm;
  s_y = s_y / s_norm;
  s_z = s_z / s_norm;

  /* Normal components are o = 1 - 2*v, so output = 0.5 + 0.5*(s.o)
   *                         = 0.5 + 0.5*(s_x+s_y+s_z) - (s.v).
   * Precompute the constant once instead of per pixel
   */
  const float c = 0.5 + 0.5 * ( s_x + s_y + s_z );

  // Number of pixels
  const uint64_t np = (uint64_t) in.width * in.height;

  float *infptr = (float*) in.data;

  // Create new (float) data buffer
  float *buffer = new float[np];

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( np > PARALLEL_THRESHOLD )
#endif
  for( uint64_t k=0; k<np; k++ ){

    const uint64_t n = k*in.channels;

    float dot_product;
    // (0,0,0) normal map pixels signify no surface data -> black
    if( infptr[n] == 0.0 && infptr[n+1] == 0.0 && infptr[n+2] == 0.0 ){
      dot_product = 0.0;
    }
    else {
      dot_product = c - ( (s_x*infptr[n]) + (s_y*infptr[n+1]) + (s_z*infptr[n+2]) );
    }

    if( dot_product < 0.0 ) dot_product = 0.0;
    else if( dot_product > 1.0 ) dot_product = 1.0;

    buffer[k] = dot_product;
  }

  // Delete old data buffer
  if( in.memoryManaged ) delete[] (float*) in.data;

  in.data = buffer;
  in.channels = 1;
  in.dataLength = (uint32_t) in.width * in.height * sizeof(float);
  in.capacity = in.dataLength;
}



// Convert a single pixel from CIELAB to sRGB
void Transform::LAB2sRGB( const float *in, float *out ){

  float L, a, b;
  float X, Y, Z;
  double cby, tmp;
  float R, G, B;

  L = in[0];
  a = in[1];
  b = in[2];

  // Convert CIELAB to XYZ
  if( L < 8.0 ) {
    Y = (L * D65_Y0) / 903.3;
    cby = 7.787 * (Y / D65_Y0) + 16.0 / 116.0;
  }
  else {
    cby = (L + 16.0) / 116.0;
    Y = D65_Y0 * cby * cby * cby;
  }

  tmp = a / 500.0 + cby;
  if( tmp < 0.2069 ) X = D65_X0 * (tmp - 0.13793) / 7.787;
  else X = D65_X0 * tmp * tmp * tmp;

  tmp = cby - b / 200.0;
  if( tmp < 0.2069 ) Z = D65_Z0 * (tmp - 0.13793) / 7.787;
  else Z = D65_Z0 * tmp * tmp * tmp;

  X /= 100.0;
  Y /= 100.0;
  Z /= 100.0;

  // Convert from XYZ to sRGB
  R = (X * XYZ_sRGB[0][0]) + (Y * XYZ_sRGB[0][1]) + (Z * XYZ_sRGB[0][2]);
  G = (X * XYZ_sRGB[1][0]) + (Y * XYZ_sRGB[1][1]) + (Z * XYZ_sRGB[1][2]);
  B = (X * XYZ_sRGB[2][0]) + (Y * XYZ_sRGB[2][1]) + (Z * XYZ_sRGB[2][2]);

  // Clip any -ve values
  R = (R<0.0 ? 0.0 : R);
  G = (G<0.0 ? 0.0 : G);
  B = (B<0.0 ? 0.0 : B);

  // We now need to convert these to non-linear display values
  if( R <= 0.0031308 ) R *= 12.92;
  else R = 1.055 * powf( R, 1.0/2.4 ) - 0.055;

  if( G <= 0.0031308 ) G *= 12.92;
  else G = 1.055 * powf( G, 1.0/2.4 ) - 0.055;

  if( B <= 0.0031308 ) B *= 12.92;
  else B = 1.055 * powf( B, 1.0/2.4 ) - 0.055;

  // Clip to 0.0 - 1.0
  R = (R>1.0 ? 1.0 : R);
  G = (G>1.0 ? 1.0 : G);
  B = (B>1.0 ? 1.0 : B);

  // Return our normalized sRGB values
  out[0] = R;
  out[1] = G;
  out[2] = B;
}



// Convert a single pixel from normalized sRGB to CIELAB
void Transform::sRGB2LAB( const float *in, float *out ){

  float R,G,B;
  float X,Y,Z;
  float L,a,b;

  R = in[0];
  G = in[1];
  B = in[2];

  // Linearize
  if( R <= 0.04045 ) R /= 12.92;
  else R = powf( ( (R+0.055) / 1.055 ), 2.4 );

  if( G <= 0.04045 ) G /= 12.92;
  else G = powf( ( (G+0.055) / 1.055 ), 2.4 );

  if( B <= 0.04045 ) B /= 12.92;
  else B = powf( ( (B+0.055) / 1.055 ), 2.4 );

  // Linear RGB needs to be scaled to 100
  R *= 100.0;
  G *= 100.0;
  B *= 100.0;

  // Convert from linear RGB to XYZ
  X = (R * sRGB_XYZ[0][0]) + (G * sRGB_XYZ[0][1]) + (B * sRGB_XYZ[0][2]);
  Y = (R * sRGB_XYZ[1][0]) + (G * sRGB_XYZ[1][1]) + (B * sRGB_XYZ[1][2]);
  Z = (R * sRGB_XYZ[2][0]) + (G * sRGB_XYZ[2][1]) + (B * sRGB_XYZ[2][2]);

  // Scale XYZ by illuminant
  X /= D65_X0;
  Y /= D65_Y0;
  Z /= D65_Z0;

  // Convert from XYZ to CIELAB
  if( X > 0.008856452 ) X = cbrtf(X);
  else                  X = ( 7.787037037 * X ) + 0.137931034;

  if( Y > 0.008856452 ) Y = cbrtf(Y);
  else                  Y = ( 7.787037037 * Y ) + 0.137931034;

  if( Z > 0.008856452 ) Z = cbrtf(Z);
  else                  Z = ( 7.787037037 * Z ) + 0.137931034;


  L = ( 116.0 * Y ) - 16.0;
  a = 500.0 * ( X - Y );
  b = 200.0 * ( Y - Z );

  // Return our CIELAB values
  out[0] = L;
  out[1] = a;
  out[2] = b;
}



// Convert whole image from CIELAB to sRGB. Input data can be in 8 bit, 16 bit or floating point form
void Transform::LAB2sRGB( RawTile& in ){

  // Check input validity
  if( !in.valid() ) return;

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;
  if( np > (std::numeric_limits<uint32_t>::max() / sizeof(float)) ) return;

  // Output data should always be floating point
  float *output;

  // Set up our output buffer depending on input data type. If not already floating point, create new buffer
  if( in.sampleType == SampleType::FIXEDPOINT ) output = new float[np];
  else output = ((float*)in.data);

  // Parallelize code using OpenMP
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for
#endif
  for( uint64_t n=0; n<np; n+=in.channels ){

    float rgb[3];
    float cielab[3] = {0.0,0.0,0.0};

    // 8 and 16 bit TIFF require unpacking
    if( in.sampleType == SampleType::FIXEDPOINT && in.bpc == 8 ){
      unsigned char *data = (unsigned char*) in.data;
      unsigned char *ptr = &data[n];
      cielab[0] = (float)(ptr[0]) / 2.55;
      float v = ((signed char*)ptr)[1];
      cielab[1] = v;
      v = ((signed char*)ptr)[2];
      cielab[2] = v;
    }
    else if( in.sampleType == SampleType::FIXEDPOINT && in.bpc == 16 ){
      unsigned short *data = (unsigned short*) in.data;
      unsigned short *ptr = &data[n];
      cielab[0] = (ptr[0]>>1) / 327.67;
      float l = ((short*)ptr)[1] >> 8;
      cielab[1] = l;
      l = ((short*)ptr)[2] >> 8;
      cielab[2] = l;
    }
    // Floating point TIFF can be read directly
    else if( in.sampleType == SampleType::FLOATINGPOINT ){
      float *data = (float*) in.data;
      cielab[0] = data[n];
      cielab[1] = data[n+1];
      cielab[2] = data[n+2];
    }

    // Perform color conversion on this pixel
    LAB2sRGB( cielab, rgb );

    output[n]   = rgb[0];
    output[n+1] = rgb[1];
    output[n+2] = rgb[2];
  }

  // If input was not floating point, update image metadata
  if( in.sampleType == SampleType::FIXEDPOINT ){
    if( in.memoryManaged ) in.deallocate( in.data );
    in.data = (void*) output;
    in.memoryManaged = true;
    in.bpc = 32;
    in.sampleType = SampleType::FLOATINGPOINT;
    in.capacity = (uint32_t)( np * sizeof(float) );
    in.dataLength = in.capacity;
  }
}



// Convert whole image from sRGB to CIELAB - input should be normalized and in floating point format
void Transform::sRGB2LAB( RawTile& in ){

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;

  // Parallelize code using OpenMP
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for
#endif
  for( uint64_t n=0; n<np; n+=in.channels ){

    float rgb[3];
    float cielab[3];

    rgb[0] = ((float*)in.data)[n];
    rgb[1] = ((float*)in.data)[n+1];
    rgb[2] = ((float*)in.data)[n+2];

    sRGB2LAB( rgb, cielab );

    ((float*)in.data)[n]   = cielab[0];
    ((float*)in.data)[n+1] = cielab[1];
    ((float*)in.data)[n+2] = cielab[2];
  }
}



// Colormap function - produce a 3 band color mapped image from normalized input data
// Based on the routine colormap.cpp in Imagin Raytracer by Olivier Ferrand http://www.imagin-raytracer.org
// Note that the colormap is applied to only the first band of each input image
void Transform::cmap( RawTile& in, enum cmap_type cmap ){

  // Check input validity
  if( !in.valid() ) return;

  unsigned in_chan = in.channels;
  unsigned out_chan = 3;
  const uint64_t np = (uint64_t) in.width * in.height;               // pixels in input image
  const uint64_t onp = (uint64_t) in.width * in.height * out_chan;   // pixels*channels in output image

  const float max3 = 1.0/3.0;
  const float max8 = 1.0/8.0;

  float *fptr = (float*)in.data;
  float *outptr = new float[onp];

  switch(cmap){

    case HOT:
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
      for( uint64_t p=0; p<np; p++ ){
        float value = fptr[p*in_chan];
        float *outv = outptr + p*3;
        if(value>1.)
          { outv[0]=outv[1]=outv[2]=1.; }
        else if(value<=0.)
          { outv[0]=outv[1]=outv[2]=0.; }
        else if(value<max3)
          { outv[0]=3.*value; outv[1]=outv[2]=0.; }
        else if(value<2*max3)
          { outv[0]=1.; outv[1]=3.*value-1.; outv[2]=0.; }
        else if(value<1.)
          { outv[0]=outv[1]=1.; outv[2]=3.*value-2.; }
        else { outv[0]=outv[1]=outv[2]=1.; }
      }
      break;

    case COLD:
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
      for( uint64_t p=0; p<np; p++ ){
        float value = fptr[p*in_chan];
        float *outv = outptr + p*3;
        if(value>1.)
          { outv[0]=outv[1]=outv[2]=1.; }
        else if(value<=0.)
          { outv[0]=outv[1]=outv[2]=0.; }
        else if(value<max3)
          { outv[0]=outv[1]=0.; outv[2]=3.*value; }
        else if(value<2.*max3)
          { outv[0]=0.; outv[1]=3.*value-1.; outv[2]=1.; }
        else if(value<1.)
          { outv[0]=3.*value-2.; outv[1]=outv[2]=1.; }
        else {outv[0]=outv[1]=outv[2]=1.;}
      }
      break;

    case JET:
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
      for( uint64_t p=0; p<np; p++ ){
        float value = fptr[p*in_chan];
        float *outv = outptr + p*3;
        if(value<0.)
          { outv[0]=outv[1]=outv[2]=0.; }
        else if(value<max8)
          { outv[0]=outv[1]=0.; outv[2]= 4.*value + 0.5; }
        else if(value<3.*max8)
          { outv[0]=0.; outv[1]= 4.*value - 0.5; outv[2]=1.; }
        else if(value<5.*max8)
          { outv[0]= 4*value - 1.5; outv[1]=1.; outv[2]= 2.5 - 4.*value; }
        else if(value<7.*max8)
          { outv[0]= 1.; outv[1]= 3.5 -4.*value; outv[2]= 0; }
        else if(value<1.)
          { outv[0]= 4.5-4.*value; outv[1]= outv[2]= 0.; }
        else { outv[0]=0.5; outv[1]=outv[2]=0.; }
      }
      break;

    case RED:
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
      for( uint64_t p=0; p<np; p++ ){
        float value = fptr[p*in_chan];
        float *outv = outptr + p*3;
	outv[0] = value;
	outv[1] = outv[2] = 0.;
      }
      break;

    case GREEN:
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
      for( uint32_t p=0; p<np; p++ ) {
        float value = fptr[p*in_chan];
        float *outv = outptr + p*3;
	outv[0] = outv[2] = 0.;
	outv[1] = value;
      }
      break;

    case BLUE:
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
      for( uint32_t p=0; p<np; p++ ) {
        float value = fptr[p*in_chan];
        float *outv = outptr + p*3;
	outv[0] = outv[1] = 0;
	outv[2] = value;
      }
      break;

    default:
      break;

  };

  // Delete old data buffer
  if( in.memoryManaged ) delete[] (float*) in.data;
  in.data = outptr;
  in.memoryManaged = true;
  in.channels = out_chan;
  in.dataLength = (uint32_t)( onp * sizeof(float) );
  in.capacity = in.dataLength;
}



// Inversion function
void Transform::inv( RawTile& in ){

  // Check input validity
  if( !in.valid() ) return;

  uint64_t np = (uint64_t) in.width * in.height * in.channels;
  float *infptr = (float*) in.data;

  // Loop through our pixels for floating values
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for
#endif
  for( uint64_t n=0; n<np; n++ ){
    float v = infptr[n];
    infptr[n] = 1.0 - v;
  }
}



// Resize image using nearest neighbour interpolation
void Transform::interpolate_nearestneighbour( RawTile& in, unsigned int resampled_width, unsigned int resampled_height ){
  resample::resize_nearest( in, resampled_width, resampled_height );
}



// Resize image using bilinear interpolation
void Transform::interpolate_bilinear( RawTile& in, unsigned int resampled_width, unsigned int resampled_height ){
  resample::resize_bilinear( in, resampled_width, resampled_height );
}



// Resize image using bicubic interpolation
void Transform::interpolate_bicubic( RawTile& in, unsigned int resampled_width, unsigned int resampled_height ){
  resample::resize_bicubic( in, resampled_width, resampled_height );
}



// Resize image using Lanczos-2 interpolation
void Transform::interpolate_lanczos2( RawTile& in, unsigned int resampled_width, unsigned int resampled_height ){
  resample::resize_lanczos( in, resampled_width, resampled_height, 2 );
}



// Resize image using Lanczos-3 interpolation
void Transform::interpolate_lanczos3( RawTile& in, unsigned int resampled_width, unsigned int resampled_height ){
  resample::resize_lanczos( in, resampled_width, resampled_height, 3 );
}



template<typename Src, typename Dst, typename Op>
static void map_samples( const RawTile& in, unsigned char* buffer, uint64_t np, Op op ){

  const Src* src = (const Src*) in.data;
  Dst* out = (Dst*) buffer;
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
  for( uint64_t n=0; n<np; n++ ) out[n] = op( src[n] );
}

static inline double clamp01( float v ){
  const double x = v;
  return x > 0.0 ? ( x < 1.0 ? x : 1.0 ) : 0.0;
}



// Fast efficient scaling between bit depths and sample types
void Transform::scale_to_bpc( RawTile& in, unsigned int bpc, SampleType sampleType ){

  // Check input data and validate destination formats
  if( !in.valid() ) return;
  if( bpc != 8 && bpc != 16 && bpc != 32 ) return;
  if( sampleType == SampleType::FLOATINGPOINT && bpc != 32 ) return;
  if( in.sampleType == SampleType::FLOATINGPOINT ){
    if( in.bpc != 32 ) return;
  }
  else if( in.bpc != 8 && in.bpc != 16 && in.bpc != 32 ) return;
  if( in.bpc == bpc && in.sampleType == sampleType ) return;

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;

  // Make sure our byte length does not exceed uint32_t capacity
  const uint64_t bytes_per_sample = bpc / 8;
  if( np > std::numeric_limits<uint32_t>::max() / bytes_per_sample ) return;

  // Allocate our output using the target storage type
  RawTile out( 0, 0, 0, 0, in.width, in.height, in.channels, bpc );
  out.sampleType = sampleType;
  out.allocate();
  unsigned char* buffer = (unsigned char*) out.data;

  // Convert to 32 bit floating point
  if( sampleType == SampleType::FLOATINGPOINT ){

    if( in.bpc == 8 ){
      map_samples<unsigned char, float>( in, buffer, np,
        []( unsigned char v ){ return v * (1.0f / 255.0f); } );
    }
    else if( in.bpc == 16 ){
      map_samples<unsigned short, float>( in, buffer, np,
        []( unsigned short v ){ return v * (1.0f / 65535.0f); } );
    }
    else{
      map_samples<unsigned int, float>( in, buffer, np,
        []( unsigned int v ){ return v * (1.0f / 4294967295.0f); } );
    }
  }

  // Convert from 32 bit floating point, assuming normalized [0,1] data
  else if( in.sampleType == SampleType::FLOATINGPOINT ){

    // Round half-up via add-then-truncate instead of round(), which would stay
    // a scalar libm call and block SIMD auto-vectorization of this hot loop.
    // clamp01() keeps every value in [0, maxval], so x + 0.5 is non-negative,
    // truncates to the exact round-half-up result and stays in output range
    if( bpc == 8 ){
      map_samples<float, unsigned char>( in, buffer, np,
        []( float v ){ return (unsigned char)( clamp01(v) * 255.0 + 0.5 ); } );
    }
    else if( bpc == 16 ){
      map_samples<float, unsigned short>( in, buffer, np,
        []( float v ){ return (unsigned short)( clamp01(v) * 65535.0 + 0.5 ); } );
    }
    else{
      map_samples<float, unsigned int>( in, buffer, np,
        []( float v ){ return (unsigned int)( clamp01(v) * 4294967295.0 + 0.5 ); } );
    }
  }

  // Scale up to 16 bit
  else if( bpc == 16 ){

    if( in.bpc == 8 ){
      map_samples<unsigned char, unsigned short>( in, buffer, np,
        []( unsigned char v ){ return (unsigned short)( v * 257u ); } );
    }
    else{
      map_samples<unsigned int, unsigned short>( in, buffer, np,
        []( unsigned int v ){ return (unsigned short)( v >> 16 ); } );
    }
  }

  // Scale up to 32 bit
  else if( bpc == 32 ){

    if( in.bpc == 8 ){
      map_samples<unsigned char, unsigned int>( in, buffer, np,
        []( unsigned char v ){ return (unsigned int)v * 16843009u; } );
    }
    else{
      map_samples<unsigned short, unsigned int>( in, buffer, np,
        []( unsigned short v ){ return (unsigned int)v * 65537u; } );
    }
  }

  // Scale down to 8 bit
  else{

    if( in.bpc == 16 ){
      map_samples<unsigned short, unsigned char>( in, buffer, np,
        []( unsigned short v ){ return (unsigned char)( v >> 8 ); } );
    }
    else{
      map_samples<unsigned int, unsigned char>( in, buffer, np,
        []( unsigned int v ){ return (unsigned char)( v >> 24 ); } );
    }
  }

  // Free the original buffer using RawTile's storage-aware deallocator
  if( in.memoryManaged ) in.deallocate( in.data );

  // Transfer ownership of the new buffer to the input tile
  in.data = out.data;
  in.bpc = bpc;
  in.sampleType = sampleType;
  in.dataLength = out.capacity;
  in.capacity = out.capacity;
  in.memoryManaged = true;

  out.memoryManaged = false;
}



// Function to apply a contrast adjustment and quantize to the target bit depth
void Transform::contrast_and_quantize( RawTile& in, float contrast, unsigned int bpc, SampleType sample_type ){

  // Check input data
  if( !in.valid() ) return;
  if( bpc != 8 && bpc != 16 && bpc != 32 ) return;

  // Floating point output keeps the normalized samples as floats. Only the
  // contrast adjustment is applied; there is no quantization step.
  if( sample_type == SampleType::FLOATINGPOINT ){
    if( bpc != 32 || in.sampleType != SampleType::FLOATINGPOINT ) return;

    const uint64_t np = (uint64_t) in.width * in.height * in.channels;
    map_samples<float, float>( in, (unsigned char*)in.data, np,
      [contrast]( float v ){ return (float)clamp01( v * contrast ); } );

    in.bpc = 32;
    in.sampleType = SampleType::FLOATINGPOINT;
    return;
  }

  if( in.sampleType != SampleType::FLOATINGPOINT ) return;

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;

  // Make sure our byte length does not exceed uint32_t capacity
  const uint64_t bytes_per_sample = bpc / 8;
  if( np > std::numeric_limits<uint32_t>::max() / bytes_per_sample ) return;

  // Allocate our output using the target storage type
  RawTile out( 0, 0, 0, 0, in.width, in.height, in.channels, bpc );
  out.allocate();
  unsigned char* buffer = (unsigned char*) out.data;

  if( bpc == 8 ){
    const float maxval = 255.0f;
    const float cmax = maxval * contrast;
    map_samples<float, unsigned char>( in, buffer, np,
      [maxval, cmax]( float v ){
        const float x = v * cmax;
        return (unsigned char)( x >= maxval ? maxval : x > 0.0f ? x + 0.5f : 0.0f );
      } );
  }
  else if( bpc == 16 ){
    const float maxval = 65535.0f;
    const float cmax = maxval * contrast;
    map_samples<float, unsigned short>( in, buffer, np,
      [maxval, cmax]( float v ){
	const float x = v * cmax;
	return (unsigned short)( x >= maxval ? maxval : x > 0.0f ? x + 0.5f : 0.0f );
      });
  }
  else{
    const double maxval = 4294967295.0;
    const double cmax = maxval * contrast;
    map_samples<float, unsigned int>( in, buffer, np,
      [maxval, cmax]( float v ){
	const double x = (double)v * cmax;
	return (unsigned int)( x >= maxval ? maxval : x > 0.0 ? x + 0.5 : 0.0 );
      });
  }

  // Free the original buffer using RawTile's storage-aware deallocator
  if( in.memoryManaged ) in.deallocate( in.data );

  // Transfer ownership of the new buffer to the input tile
  in.data = out.data;
  in.bpc = bpc;
  in.sampleType = SampleType::FIXEDPOINT;
  in.dataLength = out.capacity;
  in.capacity = out.capacity;
  in.memoryManaged = true;

  out.memoryManaged = false;
}



// Gamma correction (exponential transform): out = in * exp(g)
void Transform::gamma( RawTile& in, float g ){

  // Check input validity
  if( !in.valid() ) return;
  if( g == 1.0 ) return;

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;
  float* infptr = (float*)in.data;

  // Loop through our pixels for floating values
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for
#endif
  for( uint64_t n=0; n<np; n++ ){
    float v = infptr[n];
    infptr[n] = powf( v<0.0 ? 0.0f : v, g );
  }
}



// Apply log transform: out = c log( 1 + in )
void Transform::log( RawTile& in ){

  // Check input validity
  if( !in.valid() ) return;

  // Need to handle input scale appropriately - log between 0-1 more linear than 0-255
  // - assume only 8 bit output for now
  float max = 255.0;

  // Scale factor
  float scale = 1.0 / logf( max + 1.0 );

  const uint64_t np = (uint64_t) in.width * in.height * in.channels;

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
  for( uint64_t i=0; i<np; i++ ){
    float v = ((float*)in.data)[i] * max;
    ((float*)in.data)[i] = scale * logf( 1.0 + v );
  }
}



template<typename T> static void rotate_typed( RawTile& in, int angle ){

  const uint64_t width = in.width;
  const uint64_t height = in.height;
  const uint64_t channels = in.channels;
  const uint64_t pixels = width * height;

  T* data = (T*) in.data;

  if( angle == 180 ){
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( pixels > PARALLEL_THRESHOLD )
#endif
    for( uint64_t i=0; i<pixels/2; i++ ){
	T* a = data + i*channels;
	T* b = data + (pixels-1-i)*channels;
	for( uint64_t k=0; k<channels; k++ ){
	  T tmp = a[k];
	  a[k] = b[k];
	  b[k] = tmp;
	}
    }
    return;
  }

  if( angle != 90 && angle != 270 ) return;

  T* buffer = new T[pixels*channels];

  if( angle == 90 ){
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( pixels > PARALLEL_THRESHOLD )
#endif
    for( uint64_t i=0; i<width; i++ ){
	uint64_t n = i*height*channels;
	for( uint64_t jj=0; jj<height; jj++ ){
	  uint64_t j = height-1-jj;
	  uint64_t index = (width*j + i)*channels;
	  for( uint64_t k=0; k<channels; k++ ){
	    buffer[n++] = data[index+k];
	  }
	}
    }
  }
  else{
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( pixels > PARALLEL_THRESHOLD )
#endif
    for( uint64_t ii=0; ii<width; ii++ ){
	uint64_t i = width-1-ii;
	uint64_t n = ii*height*channels;
	for( uint64_t j=0; j<height; j++ ){
	  uint64_t index = (width*j + i)*channels;
	  for( uint64_t k=0; k<channels; k++ ){
	    buffer[n++] = data[index+k];
	  }
	}
    }
  }

  if( in.memoryManaged ) in.deallocate( in.data );
  in.data = buffer;

  // Update metadata
  in.memoryManaged = true;
  in.capacity = (uint32_t)( pixels * channels * sizeof(T) );
  in.dataLength = in.capacity;

  unsigned int tmp = in.height;
  in.height = in.width;
  in.width = tmp;
}


// Rotation function
void Transform::rotate( RawTile& in, float angle ){

  // Check input validity
  if( !in.valid() ) return;

  // Normalize to [0,360] before converting to int
  if( !isfinite(angle) ) return;
  float normalized = fmodf( angle, 360.0f );
  if( normalized < 0.0f ) normalized += 360.0f;
  const float nearest = roundf( normalized / 90.0f ) * 90.0f;

  // Reject non-square values outside of a float precision tolerance
  const float tolerance = 4.0f * std::numeric_limits<float>::epsilon() * 360.0f;
  if( fabsf( normalized - nearest ) > tolerance ) return;

  const int rotation = (int) nearest % 360;

  // Currently implemented only for rectangular rotations
  if( rotation % 90 == 0 && rotation % 360 != 0 ){

    // Dispatch to appropriate templated version
    DISPATCH_TYPED( in, rotate_typed, rotation );
  }
}



// Convert colour to grayscale using Rec.601 weights:
//   Luminance = 0.299*R + 0.587*G + 0.114*B
// Note that we don't linearize before converting. The integer weights are
// scaled by 2^22, so the result stays in the same range as the input for any
// fixed-point bit depth.
template<typename T> static void greyscale_typed( RawTile& rawtile ){

  uint64_t np = (uint64_t) rawtile.width * rawtile.height;
  if( np > std::numeric_limits<uint32_t>::max() ) return;

  T* buffer = new T[np];
  const T* data = (const T*) rawtile.data;

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( rawtile.width*rawtile.height > PARALLEL_THRESHOLD )
#endif
  for( uint64_t i=0; i<np; i++ ){
    const uint64_t n = i*3;
    if( std::is_floating_point<T>::value ){
	float R = (float)data[n];
	float G = (float)data[n+1];
	float B = (float)data[n+2];
	if( R != R ) R = 0.0f;
	if( G != G ) G = 0.0f;
	if( B != B ) B = 0.0f;
	buffer[i] = (T)( 0.299f*R + 0.587f*G + 0.114f*B );
    }
    else{
	const uint64_t R = data[n];
	const uint64_t G = data[n+1];
	const uint64_t B = data[n+2];
	buffer[i] = (T)( ( 1254097ULL*R + 2462056ULL*G + 478151ULL*B + (1ULL<<21) ) >> 22 );
    }
  }

  if( rawtile.memoryManaged ) rawtile.deallocate( rawtile.data );
  rawtile.data = (void*) buffer;

  rawtile.memoryManaged = true;
  rawtile.channels = 1;
  rawtile.dataLength = (uint32_t)( np * sizeof(T) );
  rawtile.capacity = rawtile.dataLength;
}


void Transform::greyscale( RawTile& rawtile ){

  // Check input validity
  if( !rawtile.valid() ) return;
  if( rawtile.channels != 3 ) return;

  if( rawtile.bpc == 32 && rawtile.sampleType == SampleType::FLOATINGPOINT ) greyscale_typed<float>( rawtile );
  else if( rawtile.bpc == 32 ) greyscale_typed<unsigned int>( rawtile );
  else if( rawtile.bpc == 16 ) greyscale_typed<unsigned short>( rawtile );
  else if( rawtile.bpc == 8 ) greyscale_typed<unsigned char>( rawtile );
}


// Apply twist or channel recombination to colour or multi-channel image.
// Matrix is a vector of vectors. Each top level vector represents a row and
// contains the output transform for one output channel. Each lower level vector
// represents the columns and maps to the raw data and should contain as many
// values as there are channels in the raw input data
void Transform::twist( RawTile& rawtile, const vector< vector<float> >& matrix ){

  // Check input validity
  if( !rawtile.valid() ) return;

  const uint64_t np = (uint64_t) rawtile.width * rawtile.height;

  // Determine the number of rows and, therefore, output channels (this can be different to the number of input channels)
  int output_channels = matrix.size();

  // Output buffer
  float *output = NULL;

  // If we are creating an image with different number of output channels, create a new data buffer
  if( output_channels == rawtile.channels ) output = (float*) rawtile.data;
  else output = new float[np * output_channels];

  // Prepare flattened matrix and row sizes for efficient access
  std::vector<unsigned int> row_sizes( output_channels );
  std::vector<float> flat_matrix( (uint64_t) output_channels * rawtile.channels, 0.0f );

  for( int k = 0; k < output_channels; ++k ){
    unsigned int cols = std::min( matrix[k].size(), (size_t) rawtile.channels );
    row_sizes[k] = cols;
    std::copy( matrix[k].begin(), matrix[k].begin() + cols, flat_matrix.begin() + k * rawtile.channels );
  }

#pragma omp parallel if( rawtile.width*rawtile.height > PARALLEL_THRESHOLD )
  {
    // Create temporary buffer for our calculated values (need one for each thread)
    float* pixel = new float[output_channels];

    #pragma omp for
    for( uint64_t i=0; i<np; i++ ){

      // Pointer to input data
      const float* in = ((float*)rawtile.data) + i*rawtile.channels;

      // Compute all output channels into the temporary pixel buffer
      for( int k=0; k<output_channels; k++ ){
	float sum = 0.0f;
	const float* row = &flat_matrix[k * rawtile.channels];
	unsigned int sz = row_sizes[k];

        #pragma omp simd reduction(+:sum)
	for( unsigned int j = 0; j < sz; j++ ){
	  sum += in[j] * row[j];
	}
	pixel[k] = sum;
      }

      // Write the computed pixel values to the output buffer
      float* out = output + i*output_channels;
      for( int k=0; k<output_channels; k++ ){
	out[k] = pixel[k];
      }
    }

    delete[] pixel;
  }

  // If we have a different number of output channels, swap our buffer and update our rawtile parameters
  if( output_channels != rawtile.channels ){
    if( rawtile.memoryManaged ) delete[] (float*) rawtile.data;
    rawtile.memoryManaged = true;
    rawtile.data = output;
    rawtile.channels = output_channels;
    rawtile.dataLength = (uint32_t)( np * rawtile.channels * sizeof(float) );
    rawtile.capacity = rawtile.dataLength;
  }

}



// Flatten a multi-channel image to a given number of bands by simply stripping
// away extra bands
template<typename T> static void flatten_typed( RawTile& in, int bands ){

  uint64_t np = (uint64_t) in.width * in.height;
  uint64_t ni = 0;
  uint64_t no = 0;
  uint64_t gap = in.channels - bands;
  T* data = (T*) in.data;

  for( uint64_t i=0; i<np; i++ ){
    for( int k=0; k<bands; k++ ){
	data[ni++] = data[no++];
    }
    no += gap;
  }

  in.channels = bands;
  in.dataLength = (uint32_t)( ni * sizeof(T) );
}


void Transform::flatten( RawTile& in, int bands ){

  // Check input validity 
  if( !in.valid() ) return;
  if( bands >= in.channels ) return;

  DISPATCH_TYPED( in, flatten_typed, bands );
}



template<typename T> static void flip_typed( RawTile& rawtile, int orientation ){

  T* data = (T*) rawtile.data;
  const uint64_t width = rawtile.width;
  const uint64_t height = rawtile.height;
  const uint64_t channels = rawtile.channels;
  const uint64_t row_samples = width * channels;
  const uint64_t pixels = width * height;

  if( orientation == 2 ){
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( pixels > PARALLEL_THRESHOLD )
#endif
    for( uint64_t y=0; y<height/2; y++ ){
      T* row_a = data + y*row_samples;
      T* row_b = data + (height-1-y)*row_samples;
      for( uint64_t i=0; i<row_samples; i++ ){
	T tmp = row_a[i];
	row_a[i] = row_b[i];
	row_b[i] = tmp;
      }
    }
  }
  else{
#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( pixels > PARALLEL_THRESHOLD )
#endif
    for( uint64_t y=0; y<height; y++ ){
      T* row = data + y*row_samples;
      for( uint64_t x=0; x<width/2; x++ ){
	T* left = row + x*channels;
	T* right = row + (width-1-x)*channels;
	for( uint64_t k=0; k<channels; k++ ){
	  T tmp = left[k];
	  left[k] = right[k];
	  right[k] = tmp;
	}
      }
    }
  }
}


// Flip image in horizontal or vertical direction (0=horizontal,1=vertical)
void Transform::flip( RawTile& rawtile, int orientation ){

  // Check input validity
  if( !rawtile.valid() ) return;

  DISPATCH_TYPED( rawtile, flip_typed, orientation );
}



// Calculate a 12 bit histogram of an image: single histogram calculated for all channels using channel average
// Note that percentile results are approximate for saturated bins
//
// Binning space: floating point samples are normalized through min/max before
// binning, while fixed point samples are binned directly on the raw full-range
// sample scale [0, 2^bpc-1] (see Histogram::fixedSampleToBin). The raw fixed
// space is self-consistent with Transform::equalize/Transform::binary, which
// read the CDF in exactly the same space. However, for a fixed source carrying
// non-full-range min/max metadata (e.g. TIFF SMin/SMax tags), a request that
// goes through normalize() (floatProcessing) converts the tile to floating
// point while the CDF remains in raw fixed space, so the normalized positions
// read past the last deposited bin and highlights collapse toward white.
// This divergence is accepted: the raw space is correct for the dominant cases
// (metadata-less scans, all 8-bit sources and every unprocessed path), and a
// single thumbnail histogram cannot simultaneously serve raw and normalized
// spaces when min/max differ from the full range.
Histogram Transform::histogram( const RawTile& in, const vector<float>& max, const vector<float>& min ){

  Histogram hist;
  hist.bits = Histogram::DEFAULT_BITS;
  hist.counts.assign( (size_t)1 << hist.bits, 0 );

  const uint64_t pixels = (uint64_t) in.width * in.height;
  if( !in.valid() ) return hist;

  const unsigned int bins = hist.bins();
  const uint64_t npc = (uint64_t) in.channels;
  const bool floating = in.sampleType == SampleType::FLOATINGPOINT;

  for( uint64_t n=0; n<pixels; n++ ){
    unsigned int bin = 0;
    const uint64_t base = n * npc;

    if( floating ){
      const float* data = (const float*) in.data;
      double value = 0.0;
      for( uint64_t k=0; k<npc; k++ ){
	float v = data[base+k];
	const float minc = (size_t)k < min.size() ? min[k] : 0.0f;
	const float maxc = (size_t)k < max.size() ? max[k] : 1.0f;
	const float diff = maxc - minc;
	// NaN is no-data: anchor it at the bottom of the range and then normalize
	// it, so it lands on bin 0 (normalized 0), exactly as normalize() maps NaN
	// to output value 0. A bare 0.0f would sit mid-range whenever min is
	// negative (e.g. [-1,1]).
	// Infinities are left to clamp to 0/1 below.
	if( fabs(diff) > 1e-30f ){
	  if( v != v ) v = minc;      // map NaN to the bottom of the range
	  v = (v - minc) / diff;      // ... then normalize it to 0 (bin 0)
	}
	else v = 0.0f;
	value += std::max( 0.0f, std::min( 1.0f, v ) );
      }
      value /= (double) npc;
      bin = Histogram::clampBin( (unsigned int) floor( value * (bins - 1) ), bins );
    }
    else{
      double value = 0.0;
      if( in.bpc <= 8 ){
	const unsigned char* data = (const unsigned char*) in.data;
	for( uint64_t k=0; k<npc; k++ ) value += data[base+k];
      }
      else if( in.bpc == 16 ){
	const unsigned short* data = (const unsigned short*) in.data;
	for( uint64_t k=0; k<npc; k++ ) value += data[base+k];
      }
      else if( in.bpc == 32 ){
	const unsigned int* data = (const unsigned int*) in.data;
	for( uint64_t k=0; k<npc; k++ ) value += data[base+k];
      }
      // Any other depth is invalid: leave value at 0.0 so the sample falls on
      // bin 0 (no-data) instead of reading the buffer as the wrong type
      value /= (double) npc;
      bin = Histogram::fixedSampleToBin( value, in.bpc, bins );
    }

    if( hist.counts[bin] < std::numeric_limits<uint16_t>::max() ){
      ++hist.counts[bin];
      ++hist.total;
    }
    else hist.saturated = true;
  }

  return hist;
}



// Calculate the threshold for binary image segmentation using Otsu's method
float Transform::threshold( const Histogram& histogram ){

  if( histogram.empty() ) return 0.0f;

  const unsigned int bins = histogram.bins();
  const uint64_t maxBin = histogram.maxBin();
  if( maxBin == 0 ) return 0.0f;

  // Calculate sum
  double sum = 0.0;
  double np = (double) histogram.total;
  for( unsigned int n=0; n<bins; n++ ){
    sum += (double)n * histogram.counts[n];
  }
  if( np <= 0.0 ){
    for( unsigned int n=0; n<bins; n++ ) np += histogram.counts[n];
  }
  if( np <= 0.0 ) return 0.0f;

  // Calculate threshold
  double wb = 0.0, wf = 0.0, mb = 0.0, mf = 0.0, sumb = 0.0, max = 0.0;
  unsigned int otsu = 0;
  for( unsigned int n=0; n<bins; n++ ){
    wb += histogram.counts[n];
    if( wb <= 0.0 ) continue;

    wf = np - wb;
    if( wf <= 0.0 ) break;

    sumb += (double) n * histogram.counts[n];
    mb = sumb / wb;
    mf = (sum-sumb) / wf;
    const double diff = wb * wf * (mb-mf) * (mb-mf);

    // Keep the LAST maximal bin on ties (>= rather than >): for a bimodal
    // histogram separated by an empty gap every split across the gap maximizes
    // the between-class variance, and the first maximal bin sits on (or inside)
    // the lower mode, yielding threshold 0 and an all-white binary() output.
    // The top of the gap classifies the lower mode as background.
    if( diff >= max ){
      otsu = n;
      max = diff;
    }
  }

  // Return a normalized threshold so that binary() can scale it to any output type
  return (float)( (double)otsu / (double)maxBin );
}



template<typename T> static void binary_typed( RawTile& in, float threshold ){

  const bool floating = std::is_floating_point<T>::value;
  const double maxval = floating ? 1.0 : (double)std::numeric_limits<T>::max();
  const double scaled = (double) threshold * maxval;
  // Round to the nearest sample for fixed-point types: truncation would turn a
  // threshold of 16/4095 (0.996 of an 8-bit sample) into t = 0 and bleach the
  // image to all-white. Floating point input keeps the exact threshold.
  const T t = floating ? (T)scaled : (T)( scaled + 0.5 );
  uint64_t np = (uint64_t) in.width * in.height;
  T* data = (T*) in.data;

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
  for( uint64_t i=0; i<np; i++ ){
    if( floating && data[i] != data[i] ) data[i] = (T)0;   // NaN -> no data
    else data[i] = ( data[i] < t ? (T)0 : (T)maxval );
  }
}


void Transform::binary( RawTile &in, float threshold ){

  // Check input validity
  if( !in.valid() ) return;

  // Convert to greyscale if necessary
  if( in.channels == 3 ) this->greyscale( in );
  if( in.channels != 1 ) return;

  DISPATCH_TYPED( in, binary_typed, threshold );
}



// Map an image through the histogram CDF. The histogram can be coarser than
// the output image, so interpolate within a bin to avoid visible banding.
template<typename T>
static void equalize_typed( RawTile& in, const Histogram& hist,
		       const vector<double>& cdf, double cdfmin, double denominator ){

  const unsigned int bins = hist.bins();
  const uint64_t np = (uint64_t) in.width * in.height * in.channels;
  const bool floating = std::is_floating_point<T>::value;
  const double maxOutput = floating ? 1.0 : (double)std::numeric_limits<T>::max();
  const double scale = maxOutput / denominator;
  T* data = (T*) in.data;

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
  for( uint64_t i=0; i<np; i++ ){

    double pos;
    if( floating ){
	const float v = isfinite( (float)data[i] ) ? (float)data[i] : 0.0f;
	const float clamped = std::max( 0.0f, std::min( 1.0f, v ) );
	pos = (double)clamped * (bins - 1);
    }
    else{
	pos = Histogram::fixedSampleToBinPos( (double)data[i], in.bpc, bins );
    }

    unsigned int b0 = (unsigned int) floor( pos );
    if( b0 >= bins ) b0 = bins - 1;
    double frac = pos - (double)b0;
    if( frac < 0.0 ) frac = 0.0;
    else if( frac > 1.0 ) frac = 1.0;

    double cv = cdf[b0];
    if( b0 + 1 < bins ) cv += frac * (cdf[b0+1] - cdf[b0]);

    double mapped = (cv - cdfmin) * scale;
    if( mapped < 0.0 ) mapped = 0.0;
    else if( mapped > maxOutput ) mapped = maxOutput;

    // mapped is clamped to [0, maxOutput] above, so round-half-up via
    // add-then-truncate is exact and avoids the scalar round() call that
    // would block SIMD vectorization of this loop
    data[i] = floating ? (T)mapped : (T)( mapped + 0.5 );
  }
}



void Transform::equalize( RawTile& in, const Histogram& histogram ){

  // Check input validity
  if( !in.valid() ) return;
  if( histogram.empty() ) return;

  const unsigned int bins = histogram.bins();
  if( bins == 0 ) return;

  // Calculate the cumulative distribution from the histogram
  vector<double> cdf( bins );
  double acc = 0.0;
  for( unsigned int i=0; i<bins; i++ ){
    acc += histogram.counts[i];
    cdf[i] = acc;
  }

  // Find the first non-empty bin
  unsigned int n0 = 0;
  while( n0 < bins && histogram.counts[n0] == 0 ) ++n0;
  if( n0 == bins ) return;

  const double cdfmin = cdf[n0];
  const double denominator = cdf[bins-1] - cdfmin;

  // Constant-valued images have no meaningful equalization
  if( denominator <= 0.0 ) return;

  DISPATCH_TYPED( in, equalize_typed, histogram, cdf, cdfmin, denominator );
}



// Apply convolution kernel to image
void Transform::convolution( RawTile& in, const vector<float>& kernel ){

  // Check input validity
  if( !in.valid() ) return;

  float* data = (float*) in.data;

  // Assign new buffer (note that np is pixels not bytes)
  const uint64_t np = (uint64_t) in.width * in.height * in.channels;
  if( np > (std::numeric_limits<uint32_t>::max() / sizeof(float)) ) return;
  float* buffer = new float[np];

  unsigned int ksize = kernel.size();
  unsigned int side = (unsigned int) sqrtf( ksize );
  int half_side = side / 2;

  // Sum kernel elements using STL accumulate function
  float total = accumulate( kernel.begin(), kernel.end(), 0.0 );

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for collapse(2) if( in.width*in.height > PARALLEL_THRESHOLD )
#endif
  for( unsigned long y=0; y<in.height; y++ ){
    for( unsigned long x=0; x<in.width; x++ ){
      for( int c=0; c < in.channels; c++) {
	uint32_t n = ((y*in.width) + x) * in.channels + c;
        double v = 0;

	for( unsigned int fy=0; fy<side; fy++ ){
	  // Note that we extend at the edges
	  // Calculate pixel y location on image
	  long iny = y + fy - half_side;
	  if( iny < 0 ) iny = 0;
	  else if( iny >= in.height ) iny = in.height - 1;

          for( unsigned int fx=0; fx<side; fx++ ){
	    // Calculate pixel x location on image
	    long inx = x + fx - half_side;
	    if( inx < 0 ) inx = 0;
	    else if( inx >= in.width ) inx = in.width - 1;

	    long i = (inx + (iny * in.width)) * in.channels + c;
            v += data[i] * kernel[(fy*side) + fx];
          }
        }
	// Normalize our values
	if( total > 0.0 ) v = v / total;
	buffer[n] = (float) v;
      }
    }
  }

  // Delete our old data buffer and instead point to our new buffer
  if( in.memoryManaged) in.deallocate( in.data );
  in.data = (void*) buffer;

  // Update metadata
  in.memoryManaged = true;
  in.capacity = (uint32_t)( np * sizeof(float) );
  in.dataLength = in.capacity;
}



// Calculate per-channel mean
vector<float> Transform::mean( const RawTile& in ){

  // Create vector and initialize values to zero
  vector<float> mean( in.channels, 0 );

  // Check input validity: return empty vector
  if( !in.valid() ) return mean;
  
  const uint64_t np = (uint64_t) in.width * in.height * in.channels;
  const uint64_t pixels = (uint64_t) in.width * in.height;

  // Sum the pixel values for each channel
  /*#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for
#endif*/
  for( uint64_t n = 0; n < np; n += in.channels ){
    for( int k = 0; k < in.channels; k++ ){
      mean[k] += (float)((float*)in.data)[n+k];
    }
  }

  // Divide to obtain mean for each channel
  for( int k = 0; k < in.channels; k++ ){
    mean[k] /= (float) pixels;
  }

  return mean;
}


// Calculate covariance between channels
vector<float> Transform::covariance( const RawTile& in, const vector<float>& means ){

  // Number of pixels – guard against division-by-zero
  uint64_t np = (uint64_t) in.width * in.height;
  if( np <= 1 ) return vector<float>( (uint64_t) in.channels * in.channels, 0.0f );

  // Global accumulator: double precision to minimize rounding error
  vector<double> globalCov( (uint64_t) in.channels * in.channels, 0.0 );

  // The tile data has already been normalised to float
  const float *data = (float *)in.data;

  // Parallel region – each thread gets its own private covariance matrix
#pragma omp parallel if( in.width * in.height > PARALLEL_THRESHOLD )
  {
    vector<double> localCov( (uint64_t) in.channels * in.channels, 0.0 );

    // Distribute pixels across threads
    #pragma omp for nowait
    for( uint64_t n = 0; n < np; n++ ){

      const float *pixel = data + n * in.channels;

      // Centered values – accumulate only the upper triangle
      for( int i = 0; i < in.channels; i++ ){
	float vi = pixel[i] - means[i];

        #pragma omp simd
	for( int j = i; j < in.channels; j++ ){
	  float vj = pixel[j] - means[j];
	  localCov[i * in.channels + j] += (double)vi * vj;
	}
      }
    }

    // Reduce thread-local matrices into the global one
#pragma omp critical
    for( size_t k = 0; k < globalCov.size(); k++ ){
      globalCov[k] += localCov[k];
    }
  }

  // Normalise by (N-1) and copy to a float vector, preserving symmetry
  vector<float> covariance( (uint64_t) in.channels * in.channels, 0.0f );
  double denom = (double)(np - 1);
  for( int i = 0; i < in.channels; i++ ){
    for( int j = i; j < in.channels; j++ ){
      float val = (float)(globalCov[i * in.channels + j] / denom);
      covariance[i * in.channels + j] = val;
      covariance[j * in.channels + i] = val;   // matrix is symmetric
    }
  }

  return covariance;
}



/// Calculate Eigenvalues and Eigenvectors. These are returned in a single STL vector where
/// vector[0] are the eigenvalues and vector[1] are the eigenvectors. The eigenvectors are stored row-wise
/// and not column-wise
vector<vector<float>> Transform::eigenvectors( const vector<float>& covariance ){

  const size_t covariance_size = covariance.size();
  const int channels = (int) sqrt( (double) covariance_size );

  // Validate that the covariance matrix size is a non-empty perfect square
  if( covariance_size == 0 || channels <= 0 || (size_t) channels * (size_t) channels != covariance_size ){
    return {};
  }

#ifdef HAVE_EIGEN3

  vector<float> values( channels, 0.0 );
  vector<float> vectors( (size_t) channels * channels, 0.0 );

  // Copy our covariance matrix to an Eigen matrix structure
  Eigen::MatrixXf cov( channels, channels );
  unsigned int n = 0;
  for( int j=0; j<channels; j++ ){
    for( int i=0; i<channels; i++ ){
      cov(i,j) = covariance[n++];
    }
  }

  // Solve to find eigenvalues and vectors - use fast solver for symmetric matrices
  Eigen::SelfAdjointEigenSolver<Eigen::MatrixXf> eigenValueSolver( cov );

  // Make sure there were no errors
  if( eigenValueSolver.info() != Eigen::Success ) return {};

  // Get Eigenvalues and load into vector
  Eigen::MatrixXf v = eigenValueSolver.eigenvalues();
  values = vector<float>( v.data(), v.data() + v.size() );

  // Eigen's solver stores eigenvectors as columns, and MatrixXf is column-major.
  // Therefore, each eigenvector k is already stored contiguously at offset [k * channels + i].
  Eigen::MatrixXf eigenvectors = eigenValueSolver.eigenvectors();

  // Make sure largest value in each eigenvector is positive
  for( Eigen::Index k = 0; k < eigenvectors.cols(); ++k ){
    // Find the coefficient with the largest absolute value
    Eigen::Index maxIndex;
    eigenvectors.col(k).cwiseAbs().maxCoeff(&maxIndex);
    // Ensure that coefficient is positive
    if (eigenvectors(maxIndex, k) < 0.0) eigenvectors.col(k) *= -1.0;
  }

  vectors = vector<float>( eigenvectors.data(), eigenvectors.data() + eigenvectors.size() );

  // Pack both eigen values and eigen vectors into single STL vector
  // with the first array item the values and the second the eigenvectors
  vector<vector<float>> eigen = {values,vectors};
  return eigen;

#else
  // Return empty eigenvectors/values when Eigen not compiled-in
  return {};
#endif
}



// Decorrelation stretch on N-band image
void Transform::decorrelation( RawTile& in, const vector<vector<float>>& eigenvectors,
                               const vector<float>& mean, const vector<float>& covariance ){

  // Basic sanity check – data must exist and there must be at least one channel
  if( !in.valid() ) return;
  if( in.sampleType != SampleType::FLOATINGPOINT || in.bpc != 32 ) return;

  const int channels = in.channels;

  // Verify that the supplied statistics match the channel count
  if( eigenvectors.size() < 2 ||
      eigenvectors[0].size() < (size_t)channels ||
      eigenvectors[1].size() < (size_t)channels * channels ||
      mean.size()        < (size_t)channels ||
      covariance.size()  < (size_t)channels * channels )
    return;

  const vector<float>& values  = eigenvectors[0];   // eigenvalues (size channels)
  const vector<float>& vectors = eigenvectors[1];   // eigenvectors (row‑wise, channels×channels)

  // Standard deviation per channel (sqrt of diagonal of covariance)
  vector<float> stddev( channels );
  for( int k = 0; k < channels; ++k ){
    float var = covariance[k * channels + k];
    stddev[k] = (var > 0.0f) ? sqrtf(var) : 0.0f;
  }

  // Scale factors - 1 / sqrt(eigenvalue) (whitening)
  vector<float> scale( channels );
  for( int k = 0; k < channels; ++k ){
    scale[k] = (values[k] > 1e-6f) ? (1.0f / sqrtf(values[k])) : 0.0f;
  }

  // Build the N×N transformation matrix T = D·V·S·Vᵀ
  // Stored row‑major as a flat vector: T[row*N + col]
  vector<float> T( (uint64_t) channels * channels, 0.0f );
  for( int j = 0; j < channels; ++j ){
    for( int i = 0; i < channels; ++i ){
      float sum = 0.0f;
      for( int k = 0; k < channels; ++k ){
        // Vectors are row‑wise: row k, column *
        sum += scale[k] * vectors[k * channels + j] * vectors[k * channels + i];
      }
      T[j * channels + i] = stddev[j] * sum;
    }
  }

  // Pre‑compute the constant bias vector: b = mean – T·mean
  vector<float> bias( channels );
  for( int j = 0; j < channels; ++j ){
    float dot = 0.0f;
    for( int i = 0; i < channels; ++i ){
      dot += T[j * channels + i] * mean[i];
    }
    bias[j] = mean[j] - dot;
  }

  const uint64_t np = (uint64_t) in.width * in.height * channels;
  float *data = (float*) in.data;

  // Fast path for 3-channel RGB: eliminates inner loops and enables SIMD vectorization
  if( channels == 3 ){
    const float T0 = T[0], T1 = T[1], T2 = T[2];
    const float T3 = T[3], T4 = T[4], T5 = T[5];
    const float T6 = T[6], T7 = T[7], T8 = T[8];
    const float b0 = bias[0], b1 = bias[1], b2 = bias[2];

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width * in.height > PARALLEL_THRESHOLD )
#endif
    for( uint64_t n = 0; n < np; n += 3 ){
      float r = data[n], g = data[n + 1], b = data[n + 2];
      float o0 = b0 + T0 * r + T1 * g + T2 * b;
      float o1 = b1 + T3 * r + T4 * g + T5 * b;
      float o2 = b2 + T6 * r + T7 * g + T8 * b;
      data[n]     = (o0 < 0.0f) ? 0.0f : (o0 > 1.0f ? 1.0f : o0);
      data[n + 1] = (o1 < 0.0f) ? 0.0f : (o1 > 1.0f ? 1.0f : o1);
      data[n + 2] = (o2 < 0.0f) ? 0.0f : (o2 > 1.0f ? 1.0f : o2);
    }
    return;
  }

  // Generic path for arbitrary channels (allocates buffer once per thread, no VLAs)
#pragma omp parallel if( in.width * in.height > PARALLEL_THRESHOLD )
  {
    vector<float> out( channels );

    #pragma omp for
    for( uint64_t n = 0; n < np; n += channels ){
      const float *pixel = data + n;
      for( int j = 0; j < channels; ++j ){
        float acc = bias[j];
        const float *Trow = &T[j * channels];
        for( int i = 0; i < channels; ++i ){
          acc += Trow[i] * pixel[i];
        }
        out[j] = (acc < 0.0f) ? 0.0f : (acc > 1.0f ? 1.0f : acc);
      }

      for( int i = 0; i < channels; ++i ){
        data[n + i] = out[i];
      }
    }
  }
}



// PCA Transform with global variance scaling
void Transform::pca( RawTile& in, const vector<vector<float>>& eigenvectors, const vector<float>& mean ){

  // Make sure we have valid image data and eigen values / vectors
  if( !in.valid() ) return;
  if( in.sampleType != SampleType::FLOATINGPOINT || in.bpc != 32 ) return;
  if( eigenvectors.size() < 2 || eigenvectors[0].empty() || eigenvectors[1].empty() ) return;

  const vector<float>& values  = eigenvectors[0];
  const vector<float>& vectors = eigenvectors[1];

  const int channels = in.channels;
  if( values.size() < (size_t) channels || vectors.size() < (uint64_t) channels * channels || mean.size() < (size_t) channels ){
    return;
  }

  // Sort component indices in descending order of eigenvalue (largest variance / PC1 first)
  vector<int> order( channels );
  for( int i = 0; i < channels; i++ ) order[i] = i;
  sort( order.begin(), order.end(), [&values]( int a, int b ){
    return values[a] > values[b];
  });

  // Precompute affine projection: out = P * x + bias
  // Using 2.75-sigma scaling (k=2.75) to map [-2.75*sigma, +2.75*sigma] to [0.0, 1.0]
  // (2.75 equates to approximately 0.6% percentile clipping - 0.3% at each low/high extremity)
  const float k_sigma = 2.75f;
  vector<float> P( (uint64_t) channels * channels, 0.0f );
  vector<float> bias( channels, 0.0f );

  for( int j = 0; j < channels; j++ ){
    int vec_idx = order[j];
    float lambda = values[vec_idx];
    float scale = (lambda > 1e-6f) ? (1.0f / (2.0f * k_sigma * sqrtf(lambda))) : 0.0f;

    float dot_mean = 0.0f;
    for( int i = 0; i < channels; i++ ){
      float v = vectors[vec_idx * channels + i];
      P[j * channels + i] = v * scale;
      dot_mean += v * mean[i];
    }
    bias[j] = 0.5f - dot_mean * scale;
  }

  const uint64_t np = (uint64_t) in.width * in.height * channels;
  float *data = (float*) in.data;

  // Fast path for 3-channel RGB: eliminates inner loops and enables SIMD vectorization
  if( channels == 3 ){
    const float P0 = P[0], P1 = P[1], P2 = P[2];
    const float P3 = P[3], P4 = P[4], P5 = P[5];
    const float P6 = P[6], P7 = P[7], P8 = P[8];
    const float b0 = bias[0], b1 = bias[1], b2 = bias[2];

#if defined(__ICC) || defined(__INTEL_COMPILER)
#pragma ivdep
#elif defined(_OPENMP)
#pragma omp parallel for if( in.width * in.height > PARALLEL_THRESHOLD )
#endif
    for( uint64_t n = 0; n < np; n += 3 ){
      float r = data[n], g = data[n + 1], b = data[n + 2];
      float o0 = b0 + P0 * r + P1 * g + P2 * b;
      float o1 = b1 + P3 * r + P4 * g + P5 * b;
      float o2 = b2 + P6 * r + P7 * g + P8 * b;
      data[n]     = (o0 < 0.0f) ? 0.0f : (o0 > 1.0f ? 1.0f : o0);
      data[n + 1] = (o1 < 0.0f) ? 0.0f : (o1 > 1.0f ? 1.0f : o1);
      data[n + 2] = (o2 < 0.0f) ? 0.0f : (o2 > 1.0f ? 1.0f : o2);
    }
    return;
  }

  // Generic path for arbitrary channels (allocates buffer once per thread)
#pragma omp parallel if( in.width * in.height > PARALLEL_THRESHOLD )
  {
    vector<float> out( channels );

    #pragma omp for
    for( uint64_t n = 0; n < np; n += channels ){
      const float *pixel = data + n;
      for( int j = 0; j < channels; ++j ){
        float acc = bias[j];
        const float *Prow = &P[j * channels];
        for( int i = 0; i < channels; ++i ){
          acc += Prow[i] * pixel[i];
        }
        out[j] = (acc < 0.0f) ? 0.0f : (acc > 1.0f ? 1.0f : acc);
      }

      for( int i = 0; i < channels; ++i ){
        data[n + i] = out[i];
      }
    }
  }
}
