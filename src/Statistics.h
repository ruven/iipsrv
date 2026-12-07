// Image statistics

/*  IIP fcgi server module

    Copyright (C) 2026 Ruven Pillay.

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


#ifndef _STATISTICS_H
#define _STATISTICS_H


#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>


/// Image histogram statistics
/** The histogram is calculated from a whole tile. Counts are stored as 16 bit values to keep the
    cached footprint small. Any bin that reaches 65535 is saturated and the saturated flag is set:
    percentile results are, therefore, approximate for saturated bins
 */
struct Histogram {

  std::vector<uint16_t> counts;  ///< Number of samples per bin
  uint32_t total;                ///< Sum of stored counts used by CDF / percentiles
  unsigned int bits;             ///< Histogram resolution in bits
  bool saturated;                ///< Whether any bin reached 65535

  /// Standard histogram resolution in bits
  /** The instance member 'bits' records the resolution an actual histogram was
      built with; DEFAULT_BITS is the standard resolution used when building histograms
   */
  static const unsigned int DEFAULT_BITS = 12;

  Histogram() : total(0), bits(0), saturated(false) { };

  /// True if the histogram holds no bins
  /** @return true if the histogram is empty, false otherwise */
  bool empty() const { return counts.empty(); };

  /// Number of bins in the histogram
  /** @return number of bins, i.e. the size of the counts vector */
  unsigned int bins() const { return (unsigned int)counts.size(); };

  /// Highest valid bin index for the currently set resolution
  /** @return (1 << bits) - 1, or 0 if bits is zero (no resolution set) */
  unsigned int maxBin() const { return bits == 0 ? 0 : (1u << bits) - 1; };

  /// Percentile-trimmed sample range
  /** Calculate the bin indices [n0, n1] bounding the central (100 - clip_percent)% of
      samples, trimming clip_percent/2 of the total sample count from each end.
      Returns the full [0, bins()-1] range for a flat/uniform image and also when
      the histogram is empty or has zero resolution
      @param clip_percent clip percentage
      @return pair (n0, n1) of bin indices bounding the central (100 - clip_percent)% of samples
   */
  std::pair<unsigned int,unsigned int> percentileRange( double clip_percent ) const
  {
    unsigned int n0 = 0, n1 = 0;

    if( bins() > 0 && maxBin() > 0 ){

      // Clip is expressed as a percentile: 100.0 for unclipped full range, 98.0 for
      // 2% clipping etc. Calculate the number of samples to clip, dividing by 200
      // as clipping is from both the top and bottom of the distribution
      const uint32_t clip_count = (uint32_t)( (double)total * ( (100.0 - clip_percent) / 200.0 ) );

      // Find the lower bound
      uint32_t accum = 0;
      while( n0 < bins() - 1 && accum + counts[n0] < clip_count ) accum += counts[n0++];

      // Find the upper bound
      n1 = bins() - 1;
      accum = 0;
      while( n1 > n0 && accum + counts[n1] < clip_count ) accum += counts[n1--];

      // Safeguard against completely flat/uniform images
      if( n1 <= n0 ){
	n0 = 0;
	n1 = bins() - 1;
      }
    }

    return std::pair<unsigned int,unsigned int>( n0, n1 );
  }

  /// Clamp a bin index to the valid range [0, bins)
  /** @param bin candidate bin index
      @param bins number of histogram bins
      @return bin clamped to the valid range [0, bins-1]
   */
  static unsigned int clampBin( unsigned int bin, unsigned int bins ){
    return bin < bins ? bin : bins - 1;
  }

  /// Map a fixed-point sample value to a bin index, clamped to [0, bins]
  /** The bin is the floor-anchored unit interval [b, b+1) of the bin position,
      matching the reader in Transform::equalize so samples are read from the
      same bin they were deposited into
      @param value fixed-point sample value
      @param bpc bit depth of the sample: 8, 16 or 32
      @param bins number of histogram bins
      @return integer bin index in [0, bins-1]
   */
  static unsigned int fixedSampleToBin( double value, unsigned int bpc, unsigned int bins ){
    // Defensive guard: bpc == 0 would make maxValue zero (divide by zero) and
    // a shift of 1ULL << bpc is undefined for bpc >= 64. The pipeline only
    // produces 8, 16 and 32 bit samples, so this cannot be reached in practice.
    if( bpc == 0 || bpc >= 64 || bins == 0 ) return 0;
    const double maxValue = bpc == 32
      ? (double)std::numeric_limits<uint32_t>::max()
      : (double)((1ULL << bpc) - 1);
    const double scaled = value * (bins - 1) / maxValue;
    return clampBin( (unsigned int)std::floor( scaled ), bins );
  }

  /// Map a fixed-point sample value to a continuous bin position in [0, bins-1]
  /** Used by equalization to interpolate within a bin
      @param value fixed-point sample value
      @param bpc bit depth of the sample: 8, 16 or 32
      @param bins number of histogram bins
      @return continuous bin position in [0, bins-1]
  */
  static double fixedSampleToBinPos( double value, unsigned int bpc, unsigned int bins ){
    if( bpc == 0 || bpc >= 64 || bins == 0 ) return 0.0;
    const double maxValue = bpc == 32
      ? (double)std::numeric_limits<uint32_t>::max()
      : (double)((1ULL << bpc) - 1);
    return value * (bins - 1) / maxValue;
  }

  /// Percentile-based contrast-stretch range in sample units
  /** Map the percentile-trimmed range [n0, n1] of this histogram (see
      percentileRange()) into sample units for a contrast stretch, updating the
      per-channel min and max in place. Histogram bins are relative to the
      histogram resolution, so they are scaled to the native sample range: for
      fixed-point samples the bounds are expressed directly in [0, 2^bpc - 1]
      and overwrite min/max; for floating-point samples the bounds are
      fractions of the sample range the histogram was built against and are
      folded into the given min/max in place.
      @param clip_percent clip percentage passed to percentileRange()
      @param fixed true for fixed-point samples, false for floating-point
      @param bpc sample bit depth (8, 16 or 32)
      @param channels number of channels in min and max
      @param min current per-channel minimum; updated in place
      @param max current per-channel maximum; updated in place
      @return the percentile-trimmed bin range (n0, n1)
   */
  std::pair<unsigned int,unsigned int> percentileStretch( double clip_percent, bool fixed,
                                                          unsigned int bpc, unsigned int channels,
                                                          std::vector<float>& min,
                                                          std::vector<float>& max ) const
  {
    const std::pair<unsigned int,unsigned int> range = percentileRange( clip_percent );
    const unsigned int n0 = range.first;
    const unsigned int n1 = range.second;

    // Histogram bins are relative to the histogram resolution, so scale to native bit depth
    const double binMax = maxBin();
    if( fixed ){
      const double scale = (double)((1ULL << bpc) - 1) / binMax;
      min.assign( channels, (float)(n0 * scale) );
      max.assign( channels, (float)(n1 * scale) );
    }
    else{
      // The histogram bins are fractions of the sample range [min,max] that they
      // were built against (see Transform::histogram), so convert the percentile
      // bounds back into sample units before normalizing. Over a [0,1] range this
      // reduces to n/maxBin (float images without SMin/SMax tags, and CIELAB after
      // LAB2sRGB), and it mirrors the FIXEDPOINT branch above, which is the same
      // operation over [0, 2^bpc-1]
      const float f0 = (float)(n0 / binMax);
      const float f1 = (float)(n1 / binMax);
      for( unsigned int k=0; k<channels; k++ ){
        const float span = max[k] - min[k];
        const float lo = min[k];
        min[k] = lo + f0 * span;
        max[k] = lo + f1 * span;
      }
    }

    return range;
  }

};

#endif
