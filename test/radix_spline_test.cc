#include "include/rs/radix_spline.h"

#include <random>
#include <unordered_set>

#include "gtest/gtest.h"
#include "include/rs/builder.h"
#include "include/rs/serializer.h"

const size_t kNumKeys = 1000;
// Number of iterations (seeds) of random positive and negative test cases.
const size_t kNumIterations = 10;
const size_t kNumRadixBits = 18;
const size_t kMaxError = 32;

namespace {

// *** Helper methods ***

template <class KeyType>
std::vector<KeyType> CreateDenseKeys() {
  std::vector<KeyType> keys;
  keys.reserve(kNumKeys);
  for (size_t i = 0; i < kNumKeys; ++i) keys.push_back(i);
  return keys;
}

template <class KeyType>
std::vector<KeyType> CreateUniqueRandomKeys(size_t seed) {
  std::unordered_set<KeyType> keys;
  keys.reserve(kNumKeys);
  std::mt19937 g(seed);
  std::uniform_int_distribution<KeyType> d(std::numeric_limits<KeyType>::min(),
                                           std::numeric_limits<KeyType>::max());
  while (keys.size() < kNumKeys) keys.insert(d(g));
  std::vector<KeyType> sorted_keys(keys.begin(), keys.end());
  std::sort(sorted_keys.begin(), sorted_keys.end());
  return sorted_keys;
}

// Creates lognormal distributed keys, possibly with duplicates.
template <class KeyType>
std::vector<KeyType> CreateSkewedKeys(size_t seed) {
  std::vector<KeyType> keys;
  keys.reserve(kNumKeys);

  // Generate lognormal values.
  std::mt19937 g(seed);
  std::lognormal_distribution<double> d(/*mean*/ 0, /*stddev=*/2);
  std::vector<double> lognormal_values;
  lognormal_values.reserve(kNumKeys);
  for (size_t i = 0; i < kNumKeys; ++i) lognormal_values.push_back(d(g));
  const auto min_max =
      std::minmax_element(lognormal_values.begin(), lognormal_values.end());
  const double min = *min_max.first;
  const double max = *min_max.second;
  const double diff = max - min;

  // Scale values to the entire `KeyType` domain.
  const auto domain =
      std::numeric_limits<KeyType>::max() - std::numeric_limits<KeyType>::min();
  for (size_t i = 0; i < kNumKeys; ++i) {
    const double ratio = (lognormal_values[i] - min) / diff;
    keys.push_back(ratio * domain);
  }

  std::sort(keys.begin(), keys.end());
  return keys;
}

template <class KeyType>
rs::RadixSpline<KeyType> CreateRadixSpline(const std::vector<KeyType>& keys) {
  auto min = std::numeric_limits<KeyType>::min();
  auto max = std::numeric_limits<KeyType>::max();
  if (keys.size() > 0) {
    min = keys.front();
    max = keys.back();
  }
  rs::Builder<KeyType> rsb(min, max, kNumRadixBits, kMaxError);
  for (const auto& key : keys) rsb.AddKey(key);
  return rsb.Finalize();
}

template <class KeyType>
bool BoundContains(const std::vector<KeyType>& keys, rs::SearchBound bound,
                   KeyType key) {
  const auto it = std::lower_bound(keys.begin() + bound.begin,
                                   keys.begin() + bound.end, key);
  if (it == keys.end()) return false;
  return *it == key;
}

// *** Tests ***

template <class T>
struct RadixSplineTest : public testing::Test {
  using KeyType = T;
};

using AllKeyTypes = testing::Types<uint32_t, uint64_t>;
TYPED_TEST_SUITE(RadixSplineTest, AllKeyTypes);

TYPED_TEST(RadixSplineTest, AddAndLookupDenseKeys) {
  using KeyType = typename TestFixture::KeyType;
  const auto keys = CreateDenseKeys<KeyType>();
  const auto rs = CreateRadixSpline(keys);
  for (const auto& key : keys)
    EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
        << "key: " << key;
}

TYPED_TEST(RadixSplineTest, AddAndLookupRandomKeysPositiveLookups) {
  using KeyType = typename TestFixture::KeyType;
  for (size_t i = 0; i < kNumIterations; ++i) {
    const auto keys = CreateUniqueRandomKeys<KeyType>(/*seed=*/i);
    const auto rs = CreateRadixSpline(keys);
    for (const auto& key : keys)
      EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
          << "key: " << key;
  }
}

TYPED_TEST(RadixSplineTest, AddAndLookupRandomIntegersNegativeLookups) {
  using KeyType = typename TestFixture::KeyType;
  for (size_t i = 0; i < kNumIterations; ++i) {
    const auto keys = CreateUniqueRandomKeys<KeyType>(/*seed=*/42 + i);
    const auto lookup_keys = CreateUniqueRandomKeys<KeyType>(/*seed=*/815 + i);
    const auto rs = CreateRadixSpline(keys);
    for (const auto& key : lookup_keys) {
      if (!BoundContains(keys, rs::SearchBound{0, keys.size()}, key))
        EXPECT_FALSE(BoundContains(keys, rs.GetSearchBound(key), key))
            << "key: " << key;
    }
  }
}

TYPED_TEST(RadixSplineTest,
           AddAndLookupRandomIntegersWithDuplicatesPositiveLookups) {
  using KeyType = typename TestFixture::KeyType;

  // Duplicate every key once.
  auto duplicated_keys = CreateUniqueRandomKeys<KeyType>(/*seed=*/42);
  const size_t size = duplicated_keys.size();
  for (size_t i = 0; i < size; ++i)
    duplicated_keys.push_back(duplicated_keys[i]);
  std::sort(duplicated_keys.begin(), duplicated_keys.end());

  const auto rs = CreateRadixSpline(duplicated_keys);
  for (const auto& key : duplicated_keys)
    EXPECT_TRUE(BoundContains(duplicated_keys, rs.GetSearchBound(key), key))
        << "key: " << key;
}

TYPED_TEST(RadixSplineTest, AddAndLookupSkewedKeysPositiveLookups) {
  using KeyType = typename TestFixture::KeyType;
  for (size_t i = 0; i < kNumIterations; ++i) {
    const auto keys = CreateSkewedKeys<KeyType>(/*seed=*/i);
    const auto rs = CreateRadixSpline(keys);
    for (const auto& key : keys)
      EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
          << "key: " << key;
  }
}

TYPED_TEST(RadixSplineTest, AddAndLookupSkewedKeysNegativeLookups) {
  using KeyType = typename TestFixture::KeyType;
  for (size_t i = 0; i < kNumIterations; ++i) {
    const auto keys = CreateSkewedKeys<KeyType>(/*seed=*/42 + i);
    const auto lookup_keys = CreateSkewedKeys<KeyType>(/*seed=*/815 + i);
    const auto rs = CreateRadixSpline(keys);
    for (const auto& key : lookup_keys) {
      if (!BoundContains(keys, rs::SearchBound{0, keys.size()}, key))
        EXPECT_FALSE(BoundContains(keys, rs.GetSearchBound(key), key))
            << "key: " << key;
    }
  }
}

TYPED_TEST(RadixSplineTest, GetEstimatedPosKeyOutOfRange) {
  using KeyType = typename TestFixture::KeyType;
  const std::vector<KeyType> keys = {1, 2, 3};
  const auto rs = CreateRadixSpline(keys);
  EXPECT_EQ(rs.GetEstimatedPosition(0), 0u);
  EXPECT_EQ(rs.GetEstimatedPosition(4), keys.size() - 1);
}

TYPED_TEST(RadixSplineTest, NoKey) {
  using KeyType = typename TestFixture::KeyType;
  const std::vector<KeyType> keys;
  const auto rs = CreateRadixSpline(keys);
  // We expect the size to be at most the size of rs::RadixSpline and the size
  // of the pre-allocated radix table.
  EXPECT_TRUE(rs.GetSize() <=
              sizeof(rs::RadixSpline<KeyType>) +
                  ((1ull << kNumRadixBits) + 1) * sizeof(uint32_t));
}

TYPED_TEST(RadixSplineTest, SingleKey) {
  using KeyType = typename TestFixture::KeyType;
  const auto key = std::numeric_limits<KeyType>::min();
  const std::vector<KeyType> keys = {key};
  const auto rs = CreateRadixSpline(keys);
  EXPECT_EQ(rs.GetEstimatedPosition(key), 0u);
  EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
      << "key: " << key;
}

TYPED_TEST(RadixSplineTest, TwoKeys) {
  using KeyType = typename TestFixture::KeyType;
  const auto key1 = std::numeric_limits<KeyType>::min();
  const auto key2 = std::numeric_limits<KeyType>::max();
  const std::vector<KeyType> keys = {key1, key2};
  const auto rs = CreateRadixSpline(keys);
  for (const auto& key : keys)
    EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
        << "key: " << key;
}

TYPED_TEST(RadixSplineTest, AllMinKeys) {
  using KeyType = typename TestFixture::KeyType;
  const auto key = std::numeric_limits<KeyType>::min();
  const std::vector<KeyType> keys(kNumKeys, key);
  const auto rs = CreateRadixSpline(keys);
  EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
      << "key: " << key;
}

TYPED_TEST(RadixSplineTest, AllMaxKeys) {
  using KeyType = typename TestFixture::KeyType;
  const auto key = std::numeric_limits<KeyType>::max();
  const std::vector<KeyType> keys(kNumKeys, key);
  const auto rs = CreateRadixSpline(keys);
  EXPECT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
      << "key: " << key;
}

TYPED_TEST(RadixSplineTest, Serialize) {
  using KeyType = typename TestFixture::KeyType;
  const auto keys = CreateDenseKeys<KeyType>();
  const auto rs = CreateRadixSpline(keys);

  rs::Serializer<KeyType> serializer;

  // Serialize.
  std::string bytes;
  serializer.ToBytes(rs, &bytes);

  // Deserialize.
  const auto rs_deserialized = serializer.FromBytes(bytes);

  ASSERT_EQ(rs.GetSize(), rs_deserialized.GetSize());
  for (const auto& key : keys)
    ASSERT_EQ(rs.GetEstimatedPosition(key),
              rs_deserialized.GetEstimatedPosition(key));
}

TYPED_TEST(RadixSplineTest, LargeRadixBucketsBinarySearchAndCorridorBounds) {
  using KeyType = typename TestFixture::KeyType;
  // Verify compact spline construction on a strictly linear CDF (2 spline
  // points; fails if orientation checks degenerate to emitting every key).
  {
    const size_t n = 1024;
    std::vector<KeyType> linear(n);
    for (size_t i = 0; i < n; ++i) linear[i] = static_cast<KeyType>(i * 5 + 3);
    rs::Builder<KeyType> rsb(linear.front(), linear.back(),
                             /*num_radix_bits=*/4,
                             /*max_error=*/8);
    for (const auto& key : linear) rsb.AddKey(key);
    const auto rs = rsb.Finalize();
    const size_t max_expected_bytes = sizeof(rs::RadixSpline<KeyType>) +
                                      ((1u << 4) + 2) * sizeof(uint32_t) +
                                      4 * sizeof(rs::Coord<KeyType>);
    ASSERT_LE(rs.GetSize(), max_expected_bytes);
  }

  // Build both convex (increasing slope) and concave (decreasing slope) CDFs
  // with many spline points per radix bucket (>= 32) so both upper/lower
  // corridor limit tightening and branchless binary search are exercised.
  const size_t n = 4096;
  std::vector<KeyType> convex_keys;
  std::vector<KeyType> concave_keys;
  convex_keys.reserve(n);
  concave_keys.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    convex_keys.push_back(static_cast<KeyType>(i * i * 3 + (i % 7) * 2 + i));
    const size_t rev = n - 1 - i;
    const size_t max_val = (n - 1) * (n - 1) * 3 + 20 + (n - 1);
    concave_keys.push_back(
        static_cast<KeyType>(max_val - (rev * rev * 3 + (rev % 7) * 2 + rev)));
  }
  for (const auto& keys : {convex_keys, concave_keys}) {
    for (size_t radix_bits : {size_t{2}, size_t{4}, size_t{6}}) {
      for (size_t max_error : {size_t{1}, size_t{2}, size_t{8}}) {
        rs::Builder<KeyType> rsb(keys.front(), keys.back(), radix_bits,
                                 max_error);
        for (const auto& key : keys) rsb.AddKey(key);
        const auto rs = rsb.Finalize();

        // Spline must remain much smaller than storing every key.
        ASSERT_LT(rs.GetSize(),
                  sizeof(rs::RadixSpline<KeyType>) +
                      ((1u << radix_bits) + 2) * sizeof(uint32_t) +
                      (n / 2) * sizeof(rs::Coord<KeyType>));

        // Verify every present key and adjacent absent keys.
        for (size_t i = 0; i < n; ++i) {
          const KeyType key = keys[i];
          const rs::SearchBound bound = rs.GetSearchBound(key);
          ASSERT_LE(bound.begin, i) << "i=" << i << " rb=" << radix_bits;
          ASSERT_GT(bound.end, i) << "i=" << i << " rb=" << radix_bits;
          ASSERT_TRUE(BoundContains(keys, bound, key));

          const double est = rs.GetEstimatedPosition(key);
          ASSERT_LE(std::fabs(est - static_cast<double>(i)),
                    static_cast<double>(max_error) + 1.0)
              << "i=" << i << " rb=" << radix_bits << " err=" << max_error;

          if (i + 1 < n && keys[i] + 1 < keys[i + 1]) {
            const KeyType absent = keys[i] + 1;
            const rs::SearchBound ab = rs.GetSearchBound(absent);
            const auto it = std::lower_bound(keys.begin() + ab.begin,
                                             keys.begin() + ab.end, absent);
            ASSERT_EQ(static_cast<size_t>(it - keys.begin()), i + 1)
                << "absent=" << absent << " rb=" << radix_bits;
          }
        }
      }
    }
  }
}

TYPED_TEST(RadixSplineTest, SkewedLargeBucketsWithDuplicates) {
  using KeyType = typename TestFixture::KeyType;
  const size_t n = 4096;
  std::mt19937 g(12345);
  std::lognormal_distribution<double> d(0.0, 2.0);
  std::vector<double> raw(n);
  for (size_t i = 0; i < n; ++i) raw[i] = d(g);
  const auto mm = std::minmax_element(raw.begin(), raw.end());
  const double diff = *mm.second - *mm.first;
  const double domain =
      static_cast<double>(std::numeric_limits<KeyType>::max() / 2);
  std::vector<KeyType> keys;
  keys.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    keys.push_back(
        static_cast<KeyType>(((raw[i] - *mm.first) / diff) * domain));
  }
  std::sort(keys.begin(), keys.end());

  rs::Builder<KeyType> rsb(keys.front(), keys.back(), /*num_radix_bits=*/6,
                           /*max_error=*/2);
  for (const auto& key : keys) rsb.AddKey(key);
  const auto rs = rsb.Finalize();

  for (const auto& key : keys) {
    ASSERT_TRUE(BoundContains(keys, rs.GetSearchBound(key), key))
        << "key: " << key;
  }
}

}  // namespace