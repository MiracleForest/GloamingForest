#pragma once

#ifdef GF_CLIENT
#include "mc/client/renderer/Tessellator.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/core/math/Vec3.h"

namespace gf::client::render {

inline void quad(Tessellator& tess, Vec3 const& a, Vec2 const& uvA, Vec3 const& b, Vec2 const& uvB,
                 Vec3 const& c, Vec2 const& uvC, Vec3 const& d, Vec2 const& uvD) {
#if GF_LL_VERSION >= 2660
    auto vertex = [&](Vec3 const& pos, Vec2 const& uv) {
        tess.tex2(uv);
        tess.vertex(pos.x, pos.y, pos.z);
    };
    vertex(a, uvA);
    vertex(b, uvB);
    vertex(c, uvC);
    vertex(d, uvD);
#else
    tess.simpleQuad(a, uvA, b, uvB, c, uvC, d, uvD);
#endif
}

} // namespace gf::client::render
#endif
