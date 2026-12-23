#include "game/ScriptEvents.h"

#include <unordered_map>

#include "ll/api/memory/Hook.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/ScriptEventCommand.h"
#include "mod/Module.h"

namespace gf::game {

static std::unordered_map<std::string, ScriptEventHandler> handlers;

void onScriptEvent(std::string const& id, ScriptEventHandler handler) { handlers.insert_or_assign(id, handler); }
void removeScriptEvent(std::string const& id) { handlers.erase(id); }

#if GF_LL_VERSION >= 2660
// 26.60 exports Command::run, not the ScriptEventCommand execution thunk. Only inspect
// the subclass after the registry has identified it, and leave denied commands to Bedrock.
LL_TYPE_INSTANCE_HOOK(
    ForestScriptEventHook, ll::memory::HookPriority::Normal, Command, &Command::run,
    void, CommandOrigin const& source, CommandOutput& output
) {
    if (!mRegistry || getCommandName() != "scriptevent" || source.getPermissionsLevel() < mPermissionLevel)
        return origin(source, output);
    auto const& id = static_cast<ScriptEventCommand const&>(*thisFor<Command>()).mMessageId.get();
#else
LL_TYPE_INSTANCE_HOOK(
    ForestScriptEventHook, ll::memory::HookPriority::Normal, ScriptEventCommand, &ScriptEventCommand::$execute,
    void, CommandOrigin const& source, CommandOutput& output
) {
    auto const& id = mMessageId.get();
#endif
    if (auto it = handlers.find(id); it != handlers.end()) return it->second(source, output);
    origin(source, output);
}

struct ScriptEvents {
    void install() { ForestScriptEventHook::hook(); }
    void uninstall() {
        ForestScriptEventHook::unhook();
        handlers.clear();
    }
};

} // namespace gf::game

GF_REGISTER_MODULE_ORDERED(gf::game::ScriptEvents, -1);
