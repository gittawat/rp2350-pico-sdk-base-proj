#pragma once

#include <concepts>

template <typename T>
concept Executable = requires(T command,const T const_command) {
  { command.execute() } -> std::same_as<void>;
  { const_command.name() } -> std::convertible_to<const char *>;
};
