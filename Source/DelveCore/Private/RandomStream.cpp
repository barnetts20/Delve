#include "DelveCore/RandomStream.h"

namespace delve
{
RandomStream::RandomStream(std::uint64_t seed, StreamId stream)
    : increment((static_cast<std::uint64_t>(stream) << 1u) | 1u)
{
    NextUInt32();
    state += seed;
    NextUInt32();
}

std::uint32_t RandomStream::NextUInt32()
{
    const std::uint64_t old = state;
    state = old * 6364136223846793005ull + increment;
    const std::uint32_t xorShifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
    const std::uint32_t rotation = static_cast<std::uint32_t>(old >> 59u);
    return (xorShifted >> rotation) | (xorShifted << ((32u - rotation) & 31u));
}

double RandomStream::NextUnit()
{
    return static_cast<double>(NextUInt32()) / 4294967296.0;
}
}
