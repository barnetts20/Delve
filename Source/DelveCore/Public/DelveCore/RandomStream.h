#pragma once

#include "DelveCore/Api.h"

#include <cstdint>

namespace delve
{
// Each system draws from its own stream, so opening a chest can't change the next shot.
enum class StreamId : std::uint64_t
{
    Floor = 1,
    Loot = 2,
    Combat = 3,
    Preview = 4,
    Deck = 5
};

// PCG32. Written here because the standard library's distributions
// give different numbers on different compilers.
class RandomStream
{
public:
    DELVECORE_API RandomStream(std::uint64_t seed, StreamId stream);

    DELVECORE_API std::uint32_t NextUInt32();

    // Uniform in [0, 1).
    DELVECORE_API double NextUnit();

private:
    std::uint64_t state = 0;
    std::uint64_t increment = 0;
};
}
