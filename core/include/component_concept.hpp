#pragma once
#include <concepts>

template <typename T>
concept Component = requires(T t, const T ct) {
  { t.init() } -> std::same_as<void>;
  { t.update() } -> std::same_as<void>;
  { ct.name() } -> std::same_as<const char*>;
  { ct.event_count() } -> std::same_as<int>;
};
