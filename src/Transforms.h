/*
    Image Transforms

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


#ifndef _TRANSFORMS_H
#define _TRANSFORMS_H

#include <vector>
#include "RawTile.h"
#include "Statistics.h"


// Define round() function for older MSVC compilers
#if defined _MSC_VER && _MSC_VER<1900
inline double round(double r) { return (r > 0.0) ? floor(r + 0.5) : ceil(r - 0.5); }
#endif


enum interpolation { NEAREST, BILINEAR, CUBIC, LANCZOS2, LANCZOS3 };
enum cmap_type { HOT, COLD, JET, BLUE, GREEN, RED };


/// Image Processing Transforms
struct Transform {

 private:

  /// Private function to convert single pixel of CIELAB to sRGB
  /** @param in input buffer
      @param out output buffer
  */
  void LAB2sRGB( const float *in, float *out );


  /// Private function to convert single pixel of sRGB to CIELAB
  /** @param in input buffer
      @param out output buffer
  */
  void sRGB2LAB( const float *in, float *out );


 public:

  /// Get description of processing engine
  std::string getDescription() const { return "CPU processor"; };


  /// Function to create normalized array
  /** @param in tile data to be adjusted
      @param min : vector of minima
      @param max : vector of maxima
  */
  void normalize( RawTile& in, const std::vector<float>& max, const std::vector<float>& min );


  /// Function to apply colormap to gray images
  /** @param in tile data to be converted
      @param cmap color map to apply.
  */
  void cmap( RawTile& in, enum cmap_type cmap );


  /// Function to invert colormaps
  /** @param in tile data to be adjusted
   */
  void inv( RawTile& in );


  /// Hillshading function to simulate raking light images
  /** @param in tile input data containing normal vectors at each point
      @param h_angle angle in the horizontal plane from  12 o'clock in degrees
      @param v_angle angle in the vertical plane in degrees. 0 is flat, 90 pointing directly down.
  */
  void shade( RawTile& in, int h_angle, int v_angle );


  /// Convert from CIELAB to sRGB colour space
  /** @param in tile data to be converted */
  void LAB2sRGB( RawTile& in );


  /// Convert from sRGB to CIELAB colour space
  /** @param in tile data to be converted */
  void sRGB2LAB( RawTile& in );


  /// Fast efficient scaling between bit depths and sample types
  /** Fixed point data is scaled across the full range of the target depth.
      Floating point input is assumed to be normalized to [0,1] and floating
      point output is scaled to [0,1] from the full source range.
      @param in tile data to be converted
      @param bpc target bits per channel (8, 16 or 32)
      @param sampleType target sample type (fixed or floating point)
  */
  void scale_to_bpc( RawTile& in, unsigned int bpc, SampleType sampleType = SampleType::FIXEDPOINT );


  /// Function to apply a contrast adjustment and quantize to the target bit depth
  /** @param in normalized floating point tile data to be adjusted
      @param c contrast value
      @param bpc target bits per channel (8, 16 or 32)
      @param sample_type target sample type (FIXEDPOINT or FLOATINGPOINT)
  */
  void contrast_and_quantize( RawTile& in, float c, unsigned int bpc,
                              SampleType sample_type = SampleType::FIXEDPOINT );


  /// Apply a gamma correction (exponential transform)
  /** @param in tile input data
      @param g gamma
  */
  void gamma( RawTile& in, float g );


  /// Apply log transform: out = c log( 1 + in )
  /** @param in input image
   */
  void log( RawTile& in );


  /// Resize image using nearest neighbour interpolation
  /** @param in tile input data
      @param w target width
      @param h target height
  */
  void interpolate_nearestneighbour( RawTile& in, unsigned int w, unsigned int h );


  /// Resize image using bilinear interpolation
  /** @param in tile input data
      @param w target width
      @param h target height
  */
  void interpolate_bilinear( RawTile& in, unsigned int w, unsigned int h );


  /// Resize image using bicubic interpolation
  /** @param in tile input data
      @param w target width
      @param h target height
  */
  void interpolate_bicubic( RawTile& in, unsigned int w, unsigned int h );


  /// Resize image using Lanczos-2 interpolation
  /** @param in tile input data
      @param w target width
      @param h target height
  */
  void interpolate_lanczos2( RawTile& in, unsigned int w, unsigned int h );


  /// Resize image using Lanczos-3 interpolation
  /** @param in tile input data
      @param w target width
      @param h target height
  */
  void interpolate_lanczos3( RawTile& in, unsigned int w, unsigned int h );


  /// Rotate image - currently only by 90, 180 or 270 degrees, other values will do nothing
  /** @param in tile input data
      @param angle angle of rotation - currently only rotations by 90, 180 and 270 degrees
      are suported, for other values, no rotation will occur
  */
  void rotate( RawTile& in, float angle );


  /// Convert image to grayscale
  /** @param in input image */
  void greyscale( RawTile& in );


  /// Apply a color twist
  /** @param in input image
      @param ctw 2D color twist matrix
  */
  void twist( RawTile& in, const std::vector< std::vector<float> >& ctw );


  /// Extract bands
  /** @param in input image
      @param bands number of bands
  */
  void flatten( RawTile& in, int bands );


  /// Flip image
  /** @param in input image
      @param o orientation (0=horizontal,1=vertical)
  */
  void flip( RawTile& in, int o );


  /// Calculate histogram of an image
  /** @param in input image
      @param max max image values for each channel
      @param min min image values for each channel
      @return image histogram (single histogram for all channels)
  */
  Histogram histogram( const RawTile& in, const std::vector<float>& max, const std::vector<float>& min );


  /// Calculate threshold for binary (bi-level) segmentation
  /** @param histogram image histogram
      @return normalized threshold in the range 0-1
  */
  float threshold( const Histogram& histogram );


  /// Create binary (bi-level) image
  /** @param in input image
      @param threshold normalized threshold in the range 0-1
  */
  void binary( RawTile& in, float threshold );


  /// Apply histogram equalization to an image
  /** @param in input image
      @param histogram image histogram
  */
  void equalize( RawTile& in, const Histogram& histogram );


  /// Apply convolution
  /** @param in input image
      @param conv convolution matrix
  */
  void convolution( RawTile& in, const std::vector<float>& conv );


  /// Calculate per-channel mean
  /** @param in input image
      @return vector containing mean pixel value per channel
   */
  std::vector<float> mean( const RawTile& in );


  /// Calculate inter-band co-variance
  /** @param in input image
      @param mean vector of mean values for each channel
      @return covariance matrix
   */
  std::vector<float> covariance( const RawTile& in, const std::vector<float>& mean );


  /// Calculate eigenvectors
  /** @param covariance covariance matrix
      @return eigenvectors
   */
  std::vector<std::vector<float>> eigenvectors( const std::vector<float>& covariance );


  /// Transform image
  /** @param in input image
      @param eigenvectors vector containing eigenvectors / eigenvalues of image: values packed in the first row and vectors in the second
      @param mean vector containing mean for each channel
   */
  void pca( RawTile& in, const std::vector< std::vector<float> >& eigenvectors, const std::vector<float>& mean );


  /// Decorrelation stretch
  /** @param in input image
      @param eigenvectors vector containing eigenvectors / eigenvalues of image: values packed in the first row and vectors in the second
      @param mean vector of mean values for each channel
      @param covariance covariance matrix
   */
  void decorrelation( RawTile& in, const std::vector< std::vector<float> >& eigenvectors, const std::vector<float>& mean, const std::vector<float>& covariance );

};

#endif
