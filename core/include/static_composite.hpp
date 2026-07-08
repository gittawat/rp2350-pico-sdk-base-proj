#pragma once
#include "tuple_utils.hpp"
#include "component_concept.hpp"
#include "SEGGER_RTT.h"
#include "etl/vector.h"

template <Component... Comps>
class StaticComposite {
  etl::tuple<Comps...> mComponents;

public:
  static constexpr size_t kCount = sizeof...(Comps);

  void init_all() {
    SEGGER_RTT_WriteString(0, "[Composite] init_all (fold over comma)\r\n");
    for_each(mComponents, [](auto& c) { c.init(); });
  }

  void update_all() {
    for_each(mComponents, [](auto& c) { c.update(); });
  }

  int total_events() const {
    return [this]<std::size_t... Is>(std::index_sequence<Is...>) {
      return (... + etl::get<Is>(mComponents).event_count());
    }(std::index_sequence_for<Comps...>{});
  }

  void print_report() {
    etl::vector<const char*, kCount> names;
    etl::vector<int, kCount> counts;

    for_each(mComponents, [&](auto& c) {
      names.push_back(c.name());
      counts.push_back(c.event_count());
    });

    SEGGER_RTT_printf(0, "[Report] total=%d\r\n", total_events());
    for (size_t i = 0; i < names.size(); ++i) {
      SEGGER_RTT_printf(0, "  %s: %d\r\n", names[i], counts[i]);
    }
  }
};
