#pragma once

#include "command_concept.hpp"
#include <tuple>

template <Executable... Commands> class MacroCommand {
  private:
	std::tuple<Commands...> commands_;

  public:
	explicit MacroCommand(Commands... cmds)
	    : commands_(std::move(cmds)...) {}
	void execute() {
		std::apply([](auto&... cmd) { (cmd.execute(), ...); }, commands_);
	};

	const char* name() const {
		return "Macro";
	}
};
