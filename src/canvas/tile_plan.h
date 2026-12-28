#pragma once

#include <cstddef>
#include <cstdint>

namespace mlt::tiles {

// Walk from output towards earlier paint. A filter can only read around
// pixels it actually writes. GL supplies inclusive world bounds, compute
// supplies half-open projected bounds and a physical workspace limit.
template<class Box,class Describe,class Collect,class Stop>
bool dependencies(std::size_t first,std::size_t end,Box& reads,const Box& limit,
                  Describe describe,Collect collect,Stop stop)
{
    while (end>first) {
        if ((end&127)==0 && stop()) return false;
        auto i=--end;
        Box paint{};
        std::int64_t margin=0;
        if (!describe(i,paint,margin)) continue;
        auto clip=reads.intersect(paint);
        if (clip.empty()) continue;
        collect(i,clip);
        if (margin>0) reads.extend(clip.grow(margin).intersect(limit));
    }
    return true;
}

// The backend decides whether stroke identity includes mutable revision
// keys (editor) or immutable snapshot references (framework).
template<class Equal>
std::size_t unchanged(std::size_t before,std::size_t after,Equal equal)
{
    std::size_t i=0;
    while (i<before && i<after && equal(i)) ++i;
    return i;
}
} // namespace mlt::tiles
