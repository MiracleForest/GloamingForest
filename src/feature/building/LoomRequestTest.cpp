// U5 (building): a real loom craft with upstream's naga banner pattern, through the server's own item stack
// request handling (dx 575, rule R12).
//
// The test writes the bytes a Bedrock client sends for a loom craft (ItemStackRequestPacket: the
// banner, the dye and the pattern item put into the loom, then CraftLoom "gf_naga", the two
// consumes and the result taken to the cursor), lets the game read them (ItemStackRequestPacket
// _read, ItemStackRequestPacketPayload::toRequestBatch) and hands the batch to the simulated
// player's ItemStackNetManagerServer, as ServerNetworkHandler does for a client's packet. So the
// server's validation runs as for a player: the loom screen opened by a use on a real loom block,
// LoomMaterialContainerValidation for upstream's pattern item (Banners.cpp's slot hook), CraftHandlerLoom
// with the gf_naga pattern (BannerPattern::matchesPatternItem, Banners.cpp's hook) and the
// created-output take. A second craft asks for gf_lich with the naga pattern item: the server must
// refuse it (Java's LoomMenu offers only the patterns of #pattern_item/<boss>).

#include <cstdint>
#include <functional>

#include <fmt/format.h>
#include <iterator>
#include <string>
#include <variant>

#include "mc/deps/core/math/Vec3.h"
#include "mc/deps/core/utility/BinaryStream.h"
#include "mc/deps/core/utility/ReadOnlyBinaryStream.h"
#include "mc/deps/shared_types/legacy/ContainerType.h"
#include "mc/network/MinecraftPacketIds.h"
#include "mc/network/MinecraftPackets.h"
#include "mc/network/packet/cerealize/core/SerializationMode.h"
#include "mc/network/packet/ItemStackRequestPacket.h"
#include "mc/network/packet/cerealize/types/item_stack_request_cereal/PlaceActionData.h"
#include "mc/network/packet/cerealize/types/item_stack_request_cereal/SlotInfoData.h"
#include "mc/network/packet/item_stack_request_packet_data/RequestData.h"
#include "mc/scripting/modules/minecraft/ScriptFacing.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/server/ServerPlayer.h"
#include "mc/server/SimulatedPlayer.h"
#include "mc/server/sim/LookDuration.h"
#include "mc/world/PlayerUIContainer.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/actor/player/PlayerInventory.h"
#include "mc/world/actor/player/PlayerUISlot.h"
#include "mc/world/containers/ContainerEnumName.h"
#include "mc/world/containers/FullContainerName.h"
#include "mc/world/gamemode/GameMode.h"
#include "mc/world/gamemode/InteractionResult.h"
#include "mc/world/inventory/network/ContainerScreenContext.h"
#include "mc/world/inventory/network/ItemStackNetManagerBase.h"
#include "mc/world/inventory/network/ItemStackNetManagerServer.h"
#include "mc/world/inventory/network/ItemStackRequestActionType.h"
#include "mc/world/inventory/network/ItemStackRequestBatch.h"
#include "mc/world/item/BannerItem.h"
#include "mc/world/item/HandSlot.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/BlockPos.h"
#include "mc/world/level/block/actor/BannerPattern.h"

#include "feature/building/Building.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/ListTag.h"
#include "game/Blocks.h"
#include "game/Items.h"
#include "mod/Log.h"
#include "selftest/SelfTest.h"

namespace {

using gf::selftest::Context;
namespace b = gf::feature::building;
using Facing = ScriptModuleMinecraft::ScriptFacing;

#if GF_LL_VERSION >= 2660
// The 26.60 client uses the held pattern directly on a loom. Drive that same
// interaction with real inventory slots, including a repeated click and a refusal.
GF_REGISTER_SELFTEST("building.loom_request", [](Context& ctx) -> ll::coro::CoroTask<> {
    auto p = ctx.testPos(575, 1);
    ctx.require(co_await ctx.ensureLoaded(p), "test area loaded");
    ctx.require(ctx.setBlock(p, "minecraft:loom"), "a loom");
    auto pos = gf::game::blockPos(p);
    auto& sp = static_cast<SimulatedPlayer&>(ctx.player());
    sp.teleport(Vec3{pos.x + .5f, float(pos.y), pos.z + 2.5f}, sp.getDimensionId());
    auto& inv = sp.getInventory();
    inv.removeAllItems();
    auto banner = gf::game::items::make("minecraft:banner", 2, 15);
    auto dye = gf::game::items::make("minecraft:red_dye", 2);
    auto pattern = gf::game::items::make("gloamingforest:naga_banner_pattern");
    ctx.require(banner && dye && pattern, "loom ingredients");
    sp.simulateSetItem(*pattern, true, 0);
    inv.setItem(1, *banner);
    auto click = [&](bool first) {
        auto& hand = const_cast<ItemStack&>(sp.getSelectedItem());
        sp.mGameMode->useItemOn(hand, pos, static_cast<uchar>(Facing::South),
                                Vec3{pos.x + .5f, pos.y + .5f, pos.z + 1.f}, HandSlot::Mainhand, nullptr, first);
    };
    click(true);
    ctx.check(inv.getItem(1).mCount == 2, "no dye: no banner consumed");
    inv.setItem(2, *dye);
    click(true);
    click(false);
    ctx.check(inv.getItem(1).mCount == 1 && inv.getItem(2).mCount == 1, "one banner and one dye used");
    ctx.check(gf::game::items::idOf(inv.getItem(0)) == "gloamingforest:naga_banner_pattern", "pattern retained");
    auto const& result = inv.getItem(3);
    ctx.require(result.mCount == 1 && result.mUserData && result.mUserData->contains("Patterns"), "one result");
    auto const& layers = (*result.mUserData)["Patterns"].get<ListTag>();
    ctx.require(layers.size() == 1 && layers.front().hold<CompoundTag>(), "one layer");
    auto const& layer = static_cast<CompoundTag const&>(*layers.front());
    ctx.check(layer.toSnbt().find("gf_naga") != std::string::npos && static_cast<int>(layer["Color"]) == 1,
              "the held pattern in red, not another boss");
    ctx.check(!b::loomResult(result, "gf_invalid", 1), "reject unknown pattern ids");
    inv.removeAllItems();
    ctx.cleanupBlock(p);
});
#else
/// The bytes of an ItemStackRequestPacket as the game reads them (its default serialization mode,
/// the cereal schema of ItemStackRequestCereal::RequestData; the game's own writer gives the same
/// layout): per request the id (varint), the actions (varint count; each its variant index and its
/// ItemStackRequestActionType, then its fields), the strings to filter and their origin (int32).
/// A slot is {container (u8), dynamic id (presence byte [+ u32]), slot (u8), net id (int32 LE)}.
/// For a place all three numbers of the action header are 1, so the order of the variant index
/// and the type is told apart by the first craft: the test tries both and keeps the one read.
struct WireFormat {
    bool indexFirst = true; ///< the action's variant index before its type
};
constexpr WireFormat kFormats[]{{true}, {false}};

class RequestWriter {
public:
    explicit RequestWriter(WireFormat f) : mFormat(f) {}
    WireFormat mFormat;
    void u8(std::uint8_t v) { mBytes.push_back(static_cast<char>(v)); }
    void uvarint(std::uint32_t v) {
        while (v >= 0x80) {
            u8(static_cast<std::uint8_t>(v | 0x80));
            v >>= 7;
        }
        u8(static_cast<std::uint8_t>(v));
    }
    void varint(std::int32_t v) { uvarint((static_cast<std::uint32_t>(v) << 1) ^ static_cast<std::uint32_t>(v >> 31)); }
    void i32(std::int32_t v) {
        for (int i = 0; i < 4; ++i) u8(static_cast<std::uint8_t>((static_cast<std::uint32_t>(v) >> (8 * i)) & 0xFF));
    }
    void string(std::string const& s) {
        uvarint(static_cast<std::uint32_t>(s.size()));
        mBytes += s;
    }
    /// SlotInfoData: FullContainerName {name, optional dynamic id}, slot, net id (a positive id is
    /// the item's ItemStackNetId, a negative one the ItemStackRequestId of the request's own output)
    void slot(ContainerEnumName name, int slot, int netId) {
        u8(static_cast<std::uint8_t>(name));
        u8(0); // no dynamic container id
        u8(static_cast<std::uint8_t>(slot));
        i32(netId);
    }
    /// The action's variant index in RequestData::mActions and its ItemStackRequestActionType.
    void header(int variantIndex, ItemStackRequestActionType type) {
        if (mFormat.indexFirst) {
            u8(static_cast<std::uint8_t>(variantIndex));
            u8(static_cast<std::uint8_t>(type));
        } else {
            u8(static_cast<std::uint8_t>(type));
            u8(static_cast<std::uint8_t>(variantIndex));
        }
    }
    void take(int count, ContainerEnumName from, int fromSlot, int fromNetId, ContainerEnumName to, int toSlot, int toNetId) {
        header(0, ItemStackRequestActionType::Take);
        u8(static_cast<std::uint8_t>(count));
        slot(from, fromSlot, fromNetId);
        slot(to, toSlot, toNetId);
    }
    void place(int count, ContainerEnumName from, int fromSlot, int fromNetId, ContainerEnumName to, int toSlot, int toNetId) {
        header(1, ItemStackRequestActionType::Place);
        u8(static_cast<std::uint8_t>(count));
        slot(from, fromSlot, fromNetId);
        slot(to, toSlot, toNetId);
    }
    void consume(int count, ContainerEnumName from, int fromSlot, int fromNetId) {
        header(5, ItemStackRequestActionType::Consume);
        u8(static_cast<std::uint8_t>(count));
        slot(from, fromSlot, fromNetId);
    }
    void craftLoom(std::string const& pattern) {
        header(15, ItemStackRequestActionType::CraftLoom);
        string(pattern);
        u8(1); // times crafted
    }
    /// One request: id, actions (written by `body`, `count` of them), no strings to filter.
    template <class Fn>
    void request(int id, int count, Fn&& body) {
        varint(id);
        uvarint(static_cast<std::uint32_t>(count));
        body(*this);
        uvarint(0); // strings to filter
        i32(-1);    // their origin (the game's default)
    }
    std::string mBytes;
};

int netIdOf(ItemStack const& item) {
    auto const& v = item.mNetIdVariant->mVariant.get();
    if (auto const* id = std::get_if<ItemStackNetId>(&v)) return id->mRawId;
    return 0;
}

std::string describeSlot(ItemStackRequestCereal::SlotInfoData const& s) {
    auto const& name = s.mFullContainerName.get();
    std::string id   = "?";
    auto const& v    = s.mNetIdVariant->mVariant.get();
    if (auto const* n = std::get_if<ItemStackNetId>(&v)) id = "net " + std::to_string(n->mRawId);
    else if (auto const* r = std::get_if<ItemStackRequestId>(&v)) id = "request " + std::to_string(r->mRawId);
    return "{" + std::to_string(static_cast<int>(name.mName)) + (name.mDynamicId->has_value() ? "+" + std::to_string(**name.mDynamicId) : std::string()) + " slot "
         + std::to_string(static_cast<int>(s.mSlot)) + " " + id + "}";
}

/// The game's own bytes for what it parsed (its serializer: the layout to match).
std::string writtenBack(ItemStackRequestPacket const& pkt) {
    BinaryStream out;
    pkt.write(out);
    std::string hex;
    for (unsigned char c : out.mBuffer) hex += fmt::format("{:02x}", c);
    return hex;
}

/// What the game parsed of the first action (when a read fails, to find the field it disagrees on).
std::string describeFirst(ItemStackRequestPacket const& pkt) {
    if (pkt.mRequests->empty() || pkt.mRequests->front().mActions->empty()) return "";
    auto const& a = pkt.mRequests->front().mActions->front();
    if (auto const* p = std::get_if<ItemStackRequestCereal::PlaceActionData>(&a))
        return " parsed place x" + std::to_string(static_cast<int>(p->mAmount)) + " " + describeSlot(*p->mSource) + " -> " + describeSlot(*p->mDestination);
    return " parsed action " + std::to_string(a.index());
}

/// Writes one request batch (`write` adds the requests to a writer) in each wire format until the
/// game reads it to the last byte (ItemStackRequestPacket::_read), and hands the read batch to the
/// player's server-side manager as ServerNetworkHandler does; the error text, or "" when the game
/// took the request.
std::string sendRequest(Player& player, std::function<void(RequestWriter&)> const& write, int requests, std::string const& wantPattern) {
    static int  known = -1; // the format that worked before
    std::string tried;
    for (int i = -1; i < static_cast<int>(std::size(kFormats)); ++i) {
        if (i < 0 && known < 0) continue;
        int           f = i < 0 ? known : i;
        RequestWriter w(kFormats[f]);
        write(w);
        auto packet = MinecraftPackets::createPacket(MinecraftPacketIds::ItemStackRequest);
        if (!packet) return "no ItemStackRequestPacket";
        auto& pkt = static_cast<ItemStackRequestPacket&>(*packet);
        ReadOnlyBinaryStream stream(w.mBytes, true);
        auto                 read = pkt._read(stream);
        bool                 ok   = read && !stream.mHasOverflowed && stream.mReadPointer == w.mBytes.size();
        if (!ok) {
            std::string hex;
            for (unsigned char c : w.mBytes) hex += fmt::format("{:02x}", c);
            tried += " [format " + std::to_string(f) + ": " + (read ? std::string("read") : "error " + std::to_string(read.error().code().value())) + " at byte "
                   + std::to_string(stream.mReadPointer) + " of " + std::to_string(w.mBytes.size()) + ", read " + std::to_string(pkt.mRequests->size()) + " request(s), "
                   + (pkt.mRequests->empty() ? std::string("-") : std::to_string(pkt.mRequests->front().mActions->size())) + " action(s): " + hex + describeFirst(pkt) + " written back: " + writtenBack(pkt) + "]";
            continue;
        }
        if (known != f) gf::log().info("building: the loom request test writes ItemStackRequest format {} (variant index first {})", f, kFormats[f].indexFirst);
        known            = f;
        auto const& data = pkt.mRequests.get();
        if (static_cast<int>(data.size()) != requests) return "the game read " + std::to_string(data.size()) + " request(s)";
        if (!wantPattern.empty()) {
            bool seen = false;
            for (auto const& r : data)
                for (auto const& act : r.mActions.get())
                    if (auto const* loom = std::get_if<ItemStackRequestCereal::CraftLoomActionData>(&act)) seen = seen || *loom->mPatternNameId == wantPattern;
            if (!seen) return "the read request has no CraftLoom " + wantPattern;
        }
        auto* base = player.mItemStackNetManager.get();
        if (!base || !base->isEnabled()) return "the player has no item stack net manager";
        auto batch = pkt.toRequestBatch();
        if (!batch) return "no request batch";
        static_cast<ItemStackNetManagerServer*>(base)->handleRequestBatch(*batch, nullptr);
        return "";
    }
    return "the game read no wire format of the request to its end:" + tried;
}

ItemStack const& uiItem(Player& player, PlayerUISlot slot) { return player.mPlayerUIContainer->getItem(static_cast<int>(slot)); }

bool hasPattern(ItemStack const& banner, std::string const& nameId) {
    if (banner.isNull()) return false;
    for (auto const& [p, color] : BannerItem::getPatternAndColorPairsFromItemStack(banner))
        if (p && *p->mNameID == nameId) return true;
    return false;
}

void clearLoom(Player& player) {
    for (auto s : {PlayerUISlot::CursorSelected, PlayerUISlot::LoomInput, PlayerUISlot::LoomDye, PlayerUISlot::LoomMaterial, PlayerUISlot::CreatedItemOutput})
        player.setPlayerUIItem(s, ItemStack::EMPTY_ITEM(), false);
}

SharedTypes::Legacy::ContainerType screenOf(Player& player) {
    auto* base = player.mItemStackNetManager.get();
    return base ? base->getScreenContext().mScreenContainerType : SharedTypes::Legacy::ContainerType::None;
}

/// Requests (ids requestId, -2, -4) putting the banner and the dye from hotbar slots 0 and 1 into
/// the loom's input and dye slots (and, when `withPattern`, upstream's pattern item from slot 2 into the
/// pattern slot).
std::string placeIntoLoom(Player& player, int requestId, bool withPattern) {
    auto& inv = player.getInventory();
    int   ids[3]{};
    for (int i = 0; i < 3; ++i) {
        auto& item = const_cast<ItemStack&>(inv.getItem(i));
        if (item.isNull()) continue;
        if (netIdOf(item) == 0) item.serverInitNetId();
        ids[i] = netIdOf(item);
    }
    // one request per item (a client sends one per slot click)
    auto one = [&](int id, int from, ContainerEnumName to, PlayerUISlot slot) {
        auto write = [&](RequestWriter& w) {
            w.uvarint(1);
            w.request(id, 1, [&](RequestWriter& r) { r.place(1, ContainerEnumName::HotbarContainer, from, ids[from], to, static_cast<int>(slot), 0); });
        };
        return sendRequest(player, write, 1, "");
    };
    if (auto err = one(requestId, 0, ContainerEnumName::LoomInputContainer, PlayerUISlot::LoomInput); !err.empty()) return "banner: " + err;
    if (auto err = one(requestId - 2, 1, ContainerEnumName::LoomDyeContainer, PlayerUISlot::LoomDye); !err.empty()) return "dye: " + err;
    if (!withPattern) return "";
    if (auto err = one(requestId - 4, 2, ContainerEnumName::LoomMaterialContainer, PlayerUISlot::LoomMaterial); !err.empty()) return "pattern: " + err;
    return "";
}

/// One request exactly as a client's loom craft: CraftLoom <pattern>, the banner and the dye
/// consumed, the created result taken to the cursor. Only the pattern id differs between crafts.
std::string craftInLoom(Player& player, int requestId, std::string const& pattern) {
    int in = netIdOf(uiItem(player, PlayerUISlot::LoomInput)), dy = netIdOf(uiItem(player, PlayerUISlot::LoomDye));
    auto write = [&](RequestWriter& w) {
        w.uvarint(1);
        w.request(requestId, 4, [&](RequestWriter& r) {
        r.craftLoom(pattern);
        r.consume(1, ContainerEnumName::LoomInputContainer, static_cast<int>(PlayerUISlot::LoomInput), in);
        r.consume(1, ContainerEnumName::LoomDyeContainer, static_cast<int>(PlayerUISlot::LoomDye), dy);
        r.take(1, ContainerEnumName::CreatedOutputContainer, static_cast<int>(PlayerUISlot::CreatedItemOutput), requestId, ContainerEnumName::CursorContainer, 0, 0);
        });
    };
    return sendRequest(player, write, 1, pattern);
}

GF_REGISTER_SELFTEST("building.loom_request", [](Context& ctx) -> ll::coro::CoroTask<> {
    using CT = SharedTypes::Legacy::ContainerType;
    auto p   = ctx.testPos(575, 1);
    ctx.require(co_await ctx.ensureLoaded(p), "test area loaded");
    auto loomPos = p;
    loomPos.y += 1;
    ctx.require(ctx.setBlock(p, "minecraft:stone") && ctx.setBlock(loomPos, "minecraft:loom"), "a loom");
    BlockPos lp = gf::game::blockPos(loomPos);
    {
        auto& sp = static_cast<SimulatedPlayer&>(ctx.player());
        sp.teleport(Vec3{lp.x + 0.5f, float(lp.y), lp.z + 2.5f}, sp.getDimensionId());
        sp.getInventory().removeAllItems();
        clearLoom(sp);
    }
    co_await ctx.ticks(2);
    // Open the loom screen as the server does for a player's use of the block: a use through
    // GameMode first (LoomBlock::use). A simulated player has no client that acknowledges the
    // screen, so when the use does not set it the test asks the server to open the loom's unmanaged
    // container (what LoomBlock::use does for a real player), and last pushes the screen context the
    // server keeps for an open loom (ItemStackNetManagerServer::onContainerScreenOpen).
    {
        auto& sp = static_cast<SimulatedPlayer&>(ctx.player());
        sp.simulateLookAt(lp, sim::LookDuration::Instant);
        ItemStack empty;
        sp.simulateSetItem(empty, true, 0);
        auto& hand = const_cast<ItemStack&>(sp.getSelectedItem());
        sp.mGameMode->useItemOn(hand, lp, static_cast<uchar>(Facing::South), Vec3{lp.x + 0.5f, lp.y + 0.5f, lp.z + 1.0f}, HandSlot::Mainhand, nullptr, true);
    }
    co_await ctx.ticks(2);
    std::string opened = "a use of the loom block";
    if (screenOf(ctx.player()) != CT::Loom) {
        auto& sp = static_cast<ServerPlayer&>(ctx.player());
        sp.openUnmanagedContainer(CT::Loom, std::variant<BlockPos, ActorUniqueID>{lp});
        opened = "the server's open of the loom's unmanaged container";
        co_await ctx.ticks(1);
    }
    if (screenOf(ctx.player()) != CT::Loom) {
        auto&                  sp = ctx.player();
        ContainerScreenContext screen;
        screen.mPlayer              = &sp;
        screen.mScreenContainerType = CT::Loom;
        screen.mOwner               = std::variant<std::monostate, ActorUniqueID, BlockPos>{lp};
        if (auto* base = sp.mItemStackNetManager.get()) base->onContainerScreenOpen(screen);
        opened = "the loom screen context the server keeps for an open loom";
    }
    {
        auto* base = ctx.player().mItemStackNetManager.get();
        ctx.require(base && base->isEnabled(), "the simulated player handles item stack requests");
        auto screen = screenOf(ctx.player());
        ctx.require(screen == CT::Loom, "the loom screen is open (container type " + std::to_string(static_cast<int>(screen)) + ")");
        ctx.info("loom screen opened by " + opened);
    }

    // the client's first request: the banner, the dye and upstream's pattern item from the hotbar into the
    // loom's input, dye and pattern slots
    auto banner  = gf::game::items::make("minecraft:banner", 1, 15);
    auto dye     = gf::game::items::make("minecraft:red_dye", 1);
    auto pattern = gf::game::items::make("gloamingforest:naga_banner_pattern", 1);
    ctx.require(banner && dye && pattern, "a white banner, red dye and the naga banner pattern");
    {
        auto& sp  = ctx.player();
        auto& inv = sp.getInventory();
        inv.setItem(0, *banner);
        inv.setItem(1, *dye);
        inv.setItem(2, *pattern);
        auto err = placeIntoLoom(sp, -101, true);
        ctx.require(err.empty(), "the loom request (place): " + err);
    }
    co_await ctx.ticks(2);
    {
        auto& sp = ctx.player();
        ctx.check(gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomInput)) == "minecraft:banner", "the banner is in the loom (" + gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomInput)) + ")");
        ctx.check(gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomDye)) == "minecraft:red_dye", "the dye is in the loom");
        ctx.require(gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomMaterial)) == "gloamingforest:naga_banner_pattern",
                    "the server let upstream's pattern item into the loom's pattern slot (" + gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomMaterial)) + ")");
    }

    // the craft: CraftLoom gf_naga, the banner and the dye consumed, the result to the cursor
    {
        auto err = craftInLoom(ctx.player(), -107, "gf_naga");
        ctx.require(err.empty(), "the loom request (gf_naga): " + err);
    }
    co_await ctx.ticks(2);
    bool nagaCrafted = false;
    {
        auto&       sp     = ctx.player();
        auto const& cursor = uiItem(sp, PlayerUISlot::CursorSelected);
        nagaCrafted        = hasPattern(cursor, "gf_naga");
        ctx.check(nagaCrafted, "the server's loom made a banner with upstream's naga pattern (" + gf::game::items::idOf(cursor) + ")");
        if (nagaCrafted) {
            for (auto const& [pp, color] : BannerItem::getPatternAndColorPairsFromItemStack(cursor))
                if (pp && *pp->mNameID == "gf_naga") ctx.check(static_cast<int>(color) == 1, "in the dye's colour, red (" + std::to_string(static_cast<int>(color)) + ")");
            gf::log().info("building: the server's loom crafted a banner with gf_naga for a client request");
        }
        ctx.check(uiItem(sp, PlayerUISlot::LoomInput).isNull(), "the banner was used up");
        ctx.check(uiItem(sp, PlayerUISlot::LoomDye).isNull(), "the dye was used up");
        ctx.check(gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomMaterial)) == "gloamingforest:naga_banner_pattern", "the pattern item stays in the loom (LoomMenu keeps it)");
        sp.setPlayerUIItem(PlayerUISlot::CursorSelected, ItemStack::EMPTY_ITEM(), false);
    }

    // The same request with only the pattern id swapped to gf_lich: the naga pattern item does not
    // unlock it (Java's LoomMenu offers only the patterns of #pattern_item/<boss>), so the server
    // refuses it and consumes nothing. The naga craft above proves the request itself is valid.
    if (nagaCrafted) {
        {
            auto& sp  = ctx.player();
            auto& inv = sp.getInventory();
            inv.setItem(0, *banner);
            inv.setItem(1, *dye);
            auto err = placeIntoLoom(sp, -109, false);
            ctx.require(err.empty(), "the loom request (second place): " + err);
        }
        co_await ctx.ticks(2);
        ctx.require(gf::game::items::idOf(uiItem(ctx.player(), PlayerUISlot::LoomInput)) == "minecraft:banner", "a second banner is in the loom");
        {
            auto err = craftInLoom(ctx.player(), -113, "gf_lich");
            ctx.require(err.empty(), "the loom request (gf_lich): " + err);
        }
        co_await ctx.ticks(2);
        auto& sp = ctx.player();
        ctx.check(!hasPattern(uiItem(sp, PlayerUISlot::CursorSelected), "gf_lich"), "the naga pattern item does not make a lich banner");
        ctx.check(gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomInput)) == "minecraft:banner", "the refused craft kept the banner in the loom");
        ctx.check(gf::game::items::idOf(uiItem(sp, PlayerUISlot::LoomDye)) == "minecraft:red_dye", "the refused craft kept the dye in the loom");
    }
    {
        auto& sp = static_cast<ServerPlayer&>(ctx.player());
        clearLoom(sp);
        sp.getInventory().removeAllItems();
        sp.doDeleteContainerManager(false);
        if (auto* base = sp.mItemStackNetManager.get()) base->onContainerScreenClose();
    }
    ctx.cleanupBlock(loomPos);
    ctx.cleanupBlock(p);
});
#endif

} // namespace
