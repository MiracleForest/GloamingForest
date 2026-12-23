// U7 extension (ext/armory/ArmorHooks.h): armour toughness of upstream's armour.
#include "feature/ext/armory/ArmorHooks.h"

#include <cmath>
#include <mutex>

#include "ll/api/memory/Hook.h"

#include "mc/deps/shared_types/legacy/actor/ArmorSlot.h"
#include "mc/world/actor/Actor.h"
#include "mc/world/actor/Mob.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "core/armory/Armory.h"

namespace gf::ext::armory {

namespace {

struct Store {
    std::mutex  mutex;
    ToughnessFn toughness;
};

Store& store() {
    static Store s;
    return s;
}

ToughnessFn toughnessFn() {
    std::lock_guard lock(store().mutex);
    return store().toughness;
}

} // namespace

void setToughness(ToughnessFn fn) {
    std::lock_guard lock(store().mutex);
    store().toughness = std::move(fn);
}

int extraToughness(ItemStack const& head, ItemStack const& chest, ItemStack const& legs, ItemStack const& feet) {
    auto fn = toughnessFn();
    if (!fn) return 0;
    float sum = 0.f;
    for (auto const* s : {&head, &chest, &legs, &feet})
        if (!s->isNull()) sum += fn(*s);
    return static_cast<int>(std::lround(sum));
}

} // namespace gf::ext::armory

namespace {

using Slot = SharedTypes::Legacy::ArmorSlot;

#if GF_LL_VERSION >= 2660
// The sum is inlined in 26.60. Preserve armour bypass and any vanilla modifiers by
// applying only the difference between the two absorption curves.
LL_TYPE_INSTANCE_HOOK(
    ArmoryToughnessHook, ll::memory::HookPriority::Normal, Mob, &Mob::getDamageAfterArmorReduction,
    float, ActorDamageSource const& source, float damage
) {
    float result = origin(source, damage);
    if (result <= 0 || result >= damage) return result;
    int extra = gf::ext::armory::extraToughness(
        getArmor(Slot::Head), getArmor(Slot::Torso), getArmor(Slot::Legs), getArmor(Slot::Feet)
    );
    if (!extra) return result;
    float base = 0;
    for (auto slot : {Slot::Head, Slot::Torso, Slot::Legs, Slot::Feet}) {
        auto const& stack = getArmor(slot);
        if (!stack.isNull() && stack.mItem) base += stack.mItem->getToughnessValue();
    }
    float armor = static_cast<float>(getArmorValue());
    float before = gf::core::armory::damageAfterAbsorb(damage, armor, base);
    float after = gf::core::armory::damageAfterAbsorb(damage, armor, base + extra);
    return std::max(0.f, result - (before - after));
}
#else
LL_TYPE_INSTANCE_HOOK(ArmoryToughnessHook, ll::memory::HookPriority::Normal, Mob, &Mob::getToughnessValue, int) {
    int base = origin();
    return base + gf::ext::armory::extraToughness(getArmor(Slot::Head), getArmor(Slot::Torso), getArmor(Slot::Legs), getArmor(Slot::Feet));
}
#endif

} // namespace

namespace gf::ext::armory {

void installHooks() { ArmoryToughnessHook::hook(); }

void uninstallHooks() { ArmoryToughnessHook::unhook(); }

} // namespace gf::ext::armory
