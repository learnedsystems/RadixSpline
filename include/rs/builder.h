#pragma once

#include <cassert>
#include <cmath>
#include <limits>

#include "common.h"
#include "radix_spline.h"

namespace rs {

// Allows building a `RadixSpline` in a single pass over sorted data.
template <class KeyType>
class Builder {
 public:
  Builder(KeyType min_key, KeyType max_key, size_t num_radix_bits = 18,
          size_t max_error = 32)
      : min_key_(min_key),
        max_key_(max_key),
        num_radix_bits_(num_radix_bits),
        num_shift_bits_(GetNumShiftBits(max_key - min_key, num_radix_bits)),
        max_error_(max_error),
        max_error_double_(static_cast<double>(max_error)),
        curr_num_keys_(0),
        curr_num_distinct_keys_(0),
        prev_key_(min_key),
        prev_position_(0),
        prev_prefix_(0),
        last_{min_key, 0.0},
        upper_limit_dx_(0.0),
        upper_limit_dy_(0.0),
        lower_limit_dx_(0.0),
        lower_limit_dy_(0.0),
        prev_point_{min_key, 0.0} {
    // Initialize radix table, needs to contain all prefixes up to the largest
    // key + 1.
    const uint32_t max_prefix = (max_key - min_key) >> num_shift_bits_;
    radix_table_.resize(max_prefix + 2, 0);
  }

  // Adds a key. Assumes that keys are stored in a dense array.
  void AddKey(KeyType key) {
    if (curr_num_keys_ == 0) {
      AddKey(key, /*position=*/0);
      return;
    }
    AddKey(key, prev_position_ + 1);
  }

  // Finalizes the construction and returns a read-only `RadixSpline`.
  RadixSpline<KeyType> Finalize() {
    // Last key needs to be equal to `max_key_`.
    assert(curr_num_keys_ == 0 || prev_key_ == max_key_);

    // Ensure that `prev_key_` (== `max_key_`) is last key on spline.
    if (curr_num_keys_ > 0 && spline_points_.back().x != prev_key_)
      AddKeyToSpline(prev_key_, prev_position_);

    // Maybe even size the radix based on max key right from the start
    FinalizeRadixTable();

    return RadixSpline<KeyType>(
        min_key_, max_key_, curr_num_keys_, num_radix_bits_, num_shift_bits_,
        max_error_, std::move(radix_table_), std::move(spline_points_));
  }

 private:
  // Returns the number of shift bits based on the `diff` between the largest
  // and the smallest key. KeyType == uint32_t.
  static size_t GetNumShiftBits(uint32_t diff, size_t num_radix_bits) {
    const uint32_t clz = __builtin_clz(diff);
    if ((32 - clz) < num_radix_bits) return 0;
    return 32 - num_radix_bits - clz;
  }
  // KeyType == uint64_t.
  static size_t GetNumShiftBits(uint64_t diff, size_t num_radix_bits) {
    const uint32_t clzl = __builtin_clzl(diff);
    if ((64 - clzl) < num_radix_bits) return 0;
    return 64 - num_radix_bits - clzl;
  }

  void AddKey(KeyType key, size_t position) {
    assert(key >= min_key_ && key <= max_key_);
    // Keys need to be monotonically increasing.
    assert(key >= prev_key_);
    // Positions need to be strictly monotonically increasing.
    assert(position == 0 || position > prev_position_);

    PossiblyAddKeyToSpline(key, position);

    ++curr_num_keys_;
    prev_key_ = key;
    prev_position_ = position;
  }

  void AddKeyToSpline(KeyType key, double position) {
    last_ = {key, position};
    spline_points_.push_back(last_);
    PossiblyAddKeyToRadixTable(key);
  }

  static constexpr double precision = std::numeric_limits<double>::epsilon();

  // Cross product `dy1 * dx2 - dy2 * dx1` using one FMA; equivalent to
  // `std::fma(dy1, dx2, -std::fma(dy2, dx1, 0))` for orientation comparisons
  // against +/- `precision`.
  static double CrossProduct(const double dx1, const double dy1,
                             const double dx2, const double dy2) {
    return std::fma(dy1, dx2, -(dy2 * dx1));
  }

  void SetLimits(KeyType key, double upper_y, double lower_y) {
    assert(key >= last_.x);
    assert(upper_y >= last_.y);
    const double dx = static_cast<double>(key - last_.x);
    upper_limit_dx_ = dx;
    upper_limit_dy_ = upper_y - last_.y;
    lower_limit_dx_ = dx;
    lower_limit_dy_ = lower_y - last_.y;
  }
  void RememberPreviousCDFPoint(KeyType key, double position) {
    prev_point_ = {key, position};
  }

  // Implementation is based on `GreedySplineCorridor` from:
  // T. Neumann and S. Michel. Smooth interpolating histograms with error
  // guarantees. [BNCOD'08]
  void PossiblyAddKeyToSpline(KeyType key, double position) {
    if (curr_num_keys_ == 0) {
      // Add first CDF point to spline.
      AddKeyToSpline(key, position);
      ++curr_num_distinct_keys_;
      RememberPreviousCDFPoint(key, position);
      return;
    }

    if (key == prev_key_) {
      // No new CDF point if the key didn't change.
      return;
    }

    // New CDF point.
    ++curr_num_distinct_keys_;

    if (curr_num_distinct_keys_ == 2) {
      // Initialize upper and lower limits using the second CDF point.
      SetLimits(
          key, position + max_error_double_,
          (position < max_error_double_) ? 0.0 : position - max_error_double_);
      RememberPreviousCDFPoint(key, position);
      return;
    }

    // Compute current `upper_y` and `lower_y`.
    const double upper_y = position + max_error_double_;
    const double lower_y =
        (position < max_error_double_) ? 0.0 : position - max_error_double_;

    // Compute differences against `last_` (== `spline_points_.back()`).
    assert(key >= last_.x);
    assert(position >= last_.y);
    const double x_diff = static_cast<double>(key - last_.x);
    const double y_diff = position - last_.y;

    // `prev_point_` is the previous point on the CDF and the next candidate to
    // be added to the spline. Hence, it should be different from the `last_`
    // point on the spline.
    assert(prev_point_.x != last_.x);

    // Do we cut the error corridor?
    if (!(CrossProduct(upper_limit_dx_, upper_limit_dy_, x_diff, y_diff) >
          precision) ||
        !(CrossProduct(lower_limit_dx_, lower_limit_dy_, x_diff, y_diff) <
          -precision)) {
      // Add previous CDF point to spline.
      AddKeyToSpline(prev_point_.x, prev_point_.y);

      // Update limits relative to new `last_`.
      SetLimits(key, upper_y, lower_y);
    } else {
      assert(upper_y >= last_.y);
      const double upper_y_diff = upper_y - last_.y;
      const bool tighten_upper = CrossProduct(upper_limit_dx_, upper_limit_dy_,
                                              x_diff, upper_y_diff) > precision;
      const double lower_y_diff = lower_y - last_.y;
      const bool tighten_lower =
          CrossProduct(lower_limit_dx_, lower_limit_dy_, x_diff, lower_y_diff) <
          -precision;
      if (tighten_upper) {
        upper_limit_dx_ = x_diff;
        upper_limit_dy_ = upper_y_diff;
      }
      if (tighten_lower) {
        lower_limit_dx_ = x_diff;
        lower_limit_dy_ = lower_y_diff;
      }
    }

    RememberPreviousCDFPoint(key, position);
  }

  void PossiblyAddKeyToRadixTable(KeyType key) {
    const KeyType curr_prefix = (key - min_key_) >> num_shift_bits_;
    if (curr_prefix != prev_prefix_) {
      const uint32_t curr_index = spline_points_.size() - 1;
      for (KeyType prefix = prev_prefix_ + 1; prefix <= curr_prefix; ++prefix)
        radix_table_[prefix] = curr_index;
      prev_prefix_ = curr_prefix;
    }
  }

  void FinalizeRadixTable() {
    ++prev_prefix_;
    const uint32_t num_spline_points = spline_points_.size();
    for (; prev_prefix_ < radix_table_.size(); ++prev_prefix_)
      radix_table_[prev_prefix_] = num_spline_points;
  }

  const KeyType min_key_;
  const KeyType max_key_;
  const size_t num_radix_bits_;
  const size_t num_shift_bits_;
  const size_t max_error_;
  const double max_error_double_;

  std::vector<uint32_t> radix_table_;
  std::vector<Coord<KeyType>> spline_points_;

  size_t curr_num_keys_;
  size_t curr_num_distinct_keys_;
  KeyType prev_key_;
  size_t prev_position_;
  KeyType prev_prefix_;

  // Last added spline point (`spline_points_.back()`).
  Coord<KeyType> last_;

  // Current upper and lower error-corridor deltas relative to `last_`.
  double upper_limit_dx_;
  double upper_limit_dy_;
  double lower_limit_dx_;
  double lower_limit_dy_;

  // Previous CDF point.
  Coord<KeyType> prev_point_;
};

}  // namespace rs