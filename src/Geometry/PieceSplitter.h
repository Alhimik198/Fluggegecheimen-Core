#pragma once

#include "Geometry/RawMesh.h"

#include <vector>

namespace Fluggegecheimen::Geom
{
    // A cut gives everything on one side of it as one piece: two walls of a hollow stump, two legs of a table. Returns
    // the parts that do not hold together, largest first, or the piece as it was. Parts that touch or nearly touch (the
    // staves and hoops of a barrel) stay together; leaves and scraps go with the nearest part.
    // objectSize: diagonal of the whole object, a_maxParts: at most so many.
    [[nodiscard]] std::vector<RawMesh> SplitApart(RawMesh piece, float objectSize, int maxParts);
}
