/**
 * Platform.hpp
 * LFMM - Lock-Free Memory Management.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace lfmm_platform
{
  uint64_t page_size() noexcept;
  int open_file(const std::string & path) noexcept;
  bool close_file(int fd) noexcept;
  bool resize_file(int fd, uint64_t byte_count) noexcept;

  void * reserve_address_space(uint64_t byte_count) noexcept;
  bool release_address_space(void * memory_address, uint64_t byte_count) noexcept;

  bool map_memory_block(int fd, void * memory_address, uint64_t file_offset, uint64_t byte_count) noexcept;
  bool unmap_memory_block(void * memory_address, uint64_t byte_count) noexcept;
  bool flush_memory_block(int fd, void * memory_address, uint64_t file_offset, uint64_t byte_count) noexcept;
}
