#pragma once
#include "component_concept.hpp"
#include "pico/stdlib.h"

struct LEDBlinker {
  static constexpr uint PIN = 25;
  int mCount = 0;
  bool mState = false;

  void init() {
    gpio_init(PIN);
    gpio_set_dir(PIN, GPIO_OUT);
    gpio_put(PIN, 0);
  }
  void update() {
    mState = !mState;
    gpio_put(PIN, mState ? 1 : 0);
    ++mCount;
  }
  const char* name() const { return "LED"; }
  int event_count() const { return mCount; }
};

struct SystemTick {
  int mTicks = 0;

  void init() {}
  void update() { ++mTicks; }
  const char* name() const { return "Tick"; }
  int event_count() const { return mTicks; }
};

struct PhaseTracker {
  int mPhase = 0;

  void init() {}
  void update() { mPhase = (mPhase + 1) % 4; }
  const char* name() const { return "Phase"; }
  int event_count() const { return mPhase; }
};
