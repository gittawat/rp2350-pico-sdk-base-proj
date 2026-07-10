#pragma once

#include "command_concept.hpp"
#include <cstdint>
#include "pico/time.h"

class DelayCommand {
  private:
	uint32_t ms_;

  public:
	explicit DelayCommand(uint32_t ms)
	    : ms_(ms) {}
	void execute() {
		sleep_ms(ms_);
	}
	const char* name() const {
		return "Delay";
	}
};

static_assert(Executable<DelayCommand>);
