#pragma once

#include <string>

class CommandOrigin;
class CommandOutput;

namespace gf::game {

// Commands in a pack function must be known to Bedrock before the mod is enabled.
using ScriptEventHandler = void (*)(CommandOrigin const&, CommandOutput&);
void onScriptEvent(std::string const& id, ScriptEventHandler handler);
void removeScriptEvent(std::string const& id);

} // namespace gf::game
