#pragma once

#include "command_concept.hpp"
#include "rtt.hpp"
#include "hardware/gpio.h"

class LedOnCommand {
  public:
	explicit LedOnCommand(uint pin)
	    : pin_(pin) {};
	void execute() {
		gpio_put(pin_, 1);
		rtt::print("LedOn GPIO %u\r\n", pin_);
	};
	const char* name() const {
		return "LedOn";
	};

  private:
	uint pin_;
};

class LedOffCommand {
  public:
	explicit LedOffCommand(uint pin)
	    : pin_(pin) {};
	void execute() {
		gpio_put(pin_, 0);
		rtt::print("LedOff GPIO %u\r\n", pin_);
	};
	const char* name() const {
		return "LedOff";
	};

  private:
	uint pin_;
};

static_assert(Executable<LedOnCommand>);
static_assert(Executable<LedOffCommand>);
