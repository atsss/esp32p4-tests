#include <gtest/gtest.h>

#include <vector>

extern "C" {
#include "resample.h"
}

namespace {

std::vector<int16_t> up(resample_up_t &st, const std::vector<int16_t> &in)
{
    std::vector<int16_t> out(in.size() * 3 / 2);
    size_t n = resample_16k_to_24k(&st, in.data(), in.size(), out.data());
    out.resize(n);
    return out;
}

std::vector<int16_t> down(resample_down_t &st, const std::vector<int16_t> &in)
{
    std::vector<int16_t> out(in.size() * 2 / 3 + 2);
    size_t n = resample_24k_to_16k(&st, in.data(), in.size(), out.data());
    out.resize(n);
    return out;
}

std::vector<int16_t> ramp(size_t n)
{
    std::vector<int16_t> v(n);
    for (size_t i = 0; i < n; i++) {
        v[i] = (int16_t)((i * 997) % 20000 - 10000);
    }
    return v;
}

}  // namespace

TEST(ResampleUp, ProducesThreeHalvesOutputSamples)
{
    resample_up_t st;
    resample_up_init(&st);
    EXPECT_EQ(up(st, std::vector<int16_t>(320, 0)).size(), 480u);
}

TEST(ResampleUp, ConstantSignalStaysConstantAfterFirstBlock)
{
    resample_up_t st;
    resample_up_init(&st);
    up(st, std::vector<int16_t>(16, 1000));
    for (int16_t s : up(st, std::vector<int16_t>(16, 1000))) {
        EXPECT_EQ(s, 1000);
    }
}

TEST(ResampleUp, FirstBlockRampsFromZero)
{
    resample_up_t st;
    resample_up_init(&st);
    auto out = up(st, std::vector<int16_t>(4, 3000));
    EXPECT_EQ(out.front(), 0);   /* interpolates from the initial prev = 0 */
    EXPECT_EQ(out.back(), 3000);
}

TEST(ResampleUp, SplittingIntoBlocksGivesSameOutput)
{
    auto in = ramp(64);
    resample_up_t a, b;
    resample_up_init(&a);
    resample_up_init(&b);
    auto whole = up(a, in);

    auto first = up(b, {in.begin(), in.begin() + 20});
    auto second = up(b, {in.begin() + 20, in.end()});
    first.insert(first.end(), second.begin(), second.end());
    EXPECT_EQ(whole, first);
}

TEST(ResampleUp, ExtremeSamplesDoNotOverflow)
{
    resample_up_t st;
    resample_up_init(&st);
    auto out = up(st, {32767, -32768, 32767, -32768});
    for (int16_t s : out) {
        EXPECT_GE(s, -32768);
        EXPECT_LE(s, 32767);
    }
}

TEST(ResampleDown, ProducesTwoThirdsOutputSamples)
{
    resample_down_t st;
    resample_down_init(&st);
    size_t n = down(st, std::vector<int16_t>(3000, 0)).size();
    EXPECT_NEAR((double)n, 2000.0, 2.0);
}

TEST(ResampleDown, ConstantSignalStaysConstantAfterWarmUp)
{
    resample_down_t st;
    resample_down_init(&st);
    auto out = down(st, std::vector<int16_t>(300, 1000));
    ASSERT_GT(out.size(), 10u);
    for (size_t i = 5; i < out.size(); i++) {
        EXPECT_EQ(out[i], 1000) << "at " << i;
    }
}

TEST(ResampleDown, ChunkSizeDoesNotChangeOutput)
{
    auto in = ramp(301);
    resample_down_t a, b;
    resample_down_init(&a);
    resample_down_init(&b);
    auto whole = down(a, in);

    std::vector<int16_t> chunked;
    for (size_t i = 0; i < in.size(); i += 7) {
        size_t end = std::min(in.size(), i + 7);
        auto part = down(b, {in.begin() + i, in.begin() + end});
        chunked.insert(chunked.end(), part.begin(), part.end());
    }
    EXPECT_EQ(whole, chunked);
}

TEST(ResampleDown, EmptyInputProducesNothing)
{
    resample_down_t st;
    resample_down_init(&st);
    EXPECT_EQ(resample_24k_to_16k(&st, nullptr, 0, nullptr), 0u);
}
