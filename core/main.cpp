#include <cstdint>

#include "hardware/gpio.h"
#include "pico/stdlib.h"
#include <pico/time.h>

#include "command_concept.hpp"
#include "delay_command.hpp"
#include "led_on_off_command.hpp"
#include "macro_command.hpp"
#include "rtt.hpp"

int main() {
  rtt::init();

  const uint LED_PIN = 25;
  gpio_init(LED_PIN);
  gpio_set_dir(LED_PIN, GPIO_OUT);

  LedOnCommand led_on = LedOnCommand(LED_PIN);
  LedOffCommand led_off = LedOffCommand(LED_PIN);

  auto delay = DelayCommand(500);
  auto blink = MacroCommand(led_on, delay, led_off, delay);

  static_assert(Executable<decltype(blink)>);

  uint32_t loop_count = 0;

  while (true) {
    blink.execute();
    loop_count++;
    rtt::print("blink loop %u\r\n", loop_count);
  }
}
