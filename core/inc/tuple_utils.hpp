#pragma once
#include "etl/tuple.h"
#include <utility>

template <typename... Ts, typename F>
constexpr void for_each(etl::tuple<Ts...>& t, F&& f) {
  [&]<std::size_t... Is>(std::index_sequence<Is...>) {
    (f(etl::get<Is>(t)), ...);
  }(std::index_sequence_for<Ts...>{});
}
