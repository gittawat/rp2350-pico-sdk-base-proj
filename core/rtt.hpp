#pragma once

#include "SEGGER_RTT.h"

namespace rtt {

/**
 * @brief Initialize the SEGGER RTT system.
 */
inline void init() {
    SEGGER_RTT_Init();
}

/**
 * @brief Write a null-terminated string to a specific RTT buffer.
 * @param str The null-terminated string to write.
 * @param buffer_index The target RTT buffer index (defaults to 0).
 */
inline void write(const char* str, unsigned int buffer_index = 0) {
    SEGGER_RTT_WriteString(buffer_index, str);
}

/**
 * @brief Write a block of data to a specific RTT buffer.
 * @param buffer Pointer to the data to write.
 * @param num_bytes Number of bytes to write.
 * @param buffer_index The target RTT buffer index (defaults to 0).
 */
inline void write(const void* buffer, unsigned int num_bytes, unsigned int buffer_index = 0) {
    SEGGER_RTT_Write(buffer_index, buffer, num_bytes);
}

/**
 * @brief Print a formatted string to a specific RTT buffer (using SEGGER_RTT_printf).
 * @param buffer_index The target RTT buffer index.
 * @param format The format string.
 * @param args The format arguments.
 * @return The number of bytes written.
 */
template <typename... Args>
inline int printf(unsigned int buffer_index, const char* format, Args... args) {
    return SEGGER_RTT_printf(buffer_index, format, args...);
}

/**
 * @brief Print a formatted string to the default RTT buffer (0).
 * @param format The format string.
 * @param args The format arguments.
 * @return The number of bytes written.
 */
template <typename... Args>
inline int print(const char* format, Args... args) {
    return SEGGER_RTT_printf(0, format, args...);
}

} // namespace rtt
