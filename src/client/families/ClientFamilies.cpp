// GloamingForest - The Gloaming Forest for Minecraft: Bedrock Edition.
// Translated from the upstream 4.8 source (commit 9e40a757):
//   src/main/java/gloamingforest/block/GloamingBushBlock.java
//   src/main/java/gloamingforest/client/event/ColorHandler.java
// Copyright (c) the upstream authors (see NOTICE).
// Licensed under the GNU Lesser General Public License v2.1 or later; this translation is part
// of GloamingForest and distributed under LGPL-3.0-or-later (see COPYING.LESSER and NOTICE).
//
// Block families (F11), client mod: the client side of the families.
//
// - The family registry for the client's own block types: the client builds its block types per
//   world it joins (a remote server's blocks), so the registry looks them up again on every join
//   (the server thread of a local world reads the table it has meanwhile).
// - Climbable family blocks (upstream's climbable hollow logs, rope, iron ladder: BlockProperty::Climbable,
//   like vanilla ladders) for the client's own movement, set again on every join.
// - Leaf colours by position (ColorHandler: time, transformation, mining, sorting and rainbow oak
//   leaves, LeafColors.h) through the client.render contract's tint (gf::client::tint, F12): their
//   materials carry a tint method (tools/families), which a vanilla client fills with the biome's
//   foliage colour. Canopy and mangrove leaves blend the biome foliage colour there
//   (CANOPY_COLORIZER / MANGROVE_COLORIZER of the game's foliage colour at the position, F12's
//   a vanilla client keeps their evergreen / birch tint methods.
// - Snowy grass under snowloggables: GloamingBushBlock.updateSnowBeneath sets the grass below a bush
//   with snow in it SNOWY. Bedrock's grass has no such state: it draws its snowed side when the
//   client's grass variant (GrassBlock::calcVariant, client only) finds snow above, so the variant
//   of grass under a snowloggable family block with layers is the snowed one.

#ifdef GF_CLIENT

#include <atomic>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/client/ClientJoinLevelEvent.h"
#include "ll/api/memory/Hook.h"

#include "mc/deps/core/math/Color.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/block/GrassBlock.h"
#if GF_LL_VERSION >= 2660
#include "mc/client/renderer/block/BlockGraphics.h"
#include "mc/client/renderer/block/BlockTessellator.h"
#include "mc/client/renderer/texture/TextureUVCoordinateSet.h"
#endif

#include "client/render/Render.h"
#include "feature/ext/ui/Client.h"
#include "feature/families/Families.h"
#include "feature/families/LeafColors.h"
#include "mod/Log.h"
#include "mod/Module.h"

namespace gf::feature::families::detail {
void refreshTypes();
} // namespace gf::feature::families::detail

namespace gf::client::families {

namespace fam = gf::feature::families;

/// The grass at `pos` is under a snowloggable family block with snow in it (GloamingBushBlock's SNOWY).
bool snowyUnder(BlockSource& region, BlockPos const& pos) {
    Block const& above = region.getBlock(BlockPos{pos.x, pos.y + 1, pos.z});
    auto const*  e     = fam::entryOf(above);
    return e && e->has(fam::Snowloggable) && fam::intState(above, fam::state::Layers).value_or(0) > 0;
}

} // namespace gf::client::families

#if GF_LL_VERSION >= 2660
namespace {
thread_local BlockGraphics const* snowyGrass = nullptr;
}
LL_TYPE_INSTANCE_HOOK(
    FamiliesSnowyGrassHook,
    ll::memory::HookPriority::Normal,
    BlockTessellator,
    &BlockTessellator::tessellateBlockInWorld,
    bool,
    Tessellator& tess,
    Block const& block,
    BlockPos const& pos,
    std::bitset<6> faces,
    AirAndSimpleBlockBits const* bits
) {
    struct Scope {
        BlockGraphics const* previous = snowyGrass;
        ~Scope() { snowyGrass = previous; }
    } scope;
    snowyGrass = nullptr;
    if (mRegion && block.getTypeName() == "minecraft:grass_block" && gf::client::families::snowyUnder(*mRegion, pos))
        snowyGrass = BlockGraphics::getForBlock(block);
    return origin(tess, block, pos, faces, bits);
}
using GetTextureAt = TextureUVCoordinateSet const& (BlockGraphics::*)(BlockPos const&, uint64, int) const;
LL_TYPE_INSTANCE_HOOK(
    FamiliesSnowTextureHook,
    ll::memory::HookPriority::Normal,
    BlockGraphics,
    static_cast<GetTextureAt>(&BlockGraphics::getTexture),
    TextureUVCoordinateSet const&,
    BlockPos const& pos,
    uint64 slot,
    int variant
) {
    if (snowyGrass == this && mBlock && slot >= 2 && slot < 6)
        variant = static_cast<int>(static_cast<GrassBlock const&>(mBlock->getBlockType()).mSideColors->size());
    return origin(pos, slot, variant);
}
#else
LL_TYPE_INSTANCE_HOOK(
    FamiliesSnowyGrassHook,
    ll::memory::HookPriority::Normal,
    GrassBlock,
    &GrassBlock::calcVariant,
    int,
    BlockSource&       region,
    BlockPos const&    pos,
    mce::Color const&  baseColor
) {
    int variant = origin(region, pos, baseColor);
    // grass_side's variants: one per side colour, then the snowed side
    if (gf::client::families::snowyUnder(region, pos)) return static_cast<int>(mSideColors->size());
    return variant;
}
#endif

namespace gf::client::families {

namespace {

class ClientFamiliesModule {
public:
    void install() {
        FamiliesSnowyGrassHook::hook();
#if GF_LL_VERSION >= 2660
        FamiliesSnowTextureHook::hook();
#endif
        mJoin = ll::event::EventBus::getInstance().emplaceListener<ll::event::ClientJoinLevelEvent>([](ll::event::ClientJoinLevelEvent&) {
            fam::detail::refreshTypes(); // the joined world's own block types
            fam::applyClimbable();
        });
        static bool tinted = false;
        if (!tinted) {
            tinted = true;
            int n = 0, blended = 0;
            for (auto const* e : fam::entriesOf(fam::Family::Leaves)) {
                if (auto color = fam::leafcolors::of(e->id)) {
                    tint::registerBlock(e->id, [fn = *color](BlockPos const& p) { return fn(p.x, p.y, p.z); });
                    ++n;
                } else if (auto blend = fam::leafcolors::blendOf(e->id)) {
                    // CANOPY_COLORIZER / MANGROVE_COLORIZER of the biome foliage colour there (the
                    // game's, BiomeColors.getAverageFoliageColor); without a world (a tint asked
                    // outside a chunk mesh), ColorHandler's colour without a world:
                    // FoliageColor.getEvergreenColor / getBirchColor, without the colorizer
                    tint::registerBlock(e->id, tint::GameTintFn{[b = *blend](BlockPos const&, tint::GameColors const& game) {
                        auto foliage = game.foliage();
                        if (!foliage) return b.withoutWorld;
                        static std::atomic<bool> logged{false};
                        if (!logged.exchange(true)) log().info("families: canopy and mangrove leaves blend the biome foliage colour (#{:06X})", *foliage);
                        return b.fn(*foliage);
                    }});
                    ++blended;
                }
            }
            if (n + blended) log().info("families: {} leaf colours by position, {} blended with the biome foliage", n, blended);
        }
    }

    void uninstall() {
        ll::event::EventBus::getInstance().removeListener(mJoin);
        FamiliesSnowyGrassHook::unhook();
#if GF_LL_VERSION >= 2660
        FamiliesSnowTextureHook::unhook();
#endif
    }

private:
    ll::event::ListenerPtr mJoin;
};

} // namespace

} // namespace gf::client::families

GF_REGISTER_MODULE(gf::client::families::ClientFamiliesModule);

#endif // GF_CLIENT
