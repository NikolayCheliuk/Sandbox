/**
 * LFMM.hpp
 * LFMM - Lock-Free Memory Management.
 */

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct lfmm_config_t
{
  uint64_t max_file_size = 1ULL << 40;
  uint64_t max_address_space_size = 1ULL << 40;

  uint64_t memory_block_size = 64ULL * 1024 * 1024;
  double memory_block_extension_threshold_factor = 0.25;

  uint64_t file_chunk_size = 256ULL * 1024 * 1024;
  double file_chunk_extension_threshold_factor = 0.25;
};

enum class lfmm_result
{
  success,
  null_ptr,
  invalid_argument,
  address_space_exhausted,
  storage_error,
  closed
};

class lfmm
{
public:

  explicit lfmm(const std::string & path, lfmm_config_t config = {});
  lfmm(const lfmm &) = delete;

  ~lfmm();

  lfmm & operator = (const lfmm &) = delete;

  lfmm_result write(const void * data, size_t byte_count) noexcept;

  uint64_t reserved_byte_count() const noexcept;
  std::vector<std::string> errors() const;

private:

  struct memory_block
  {
    std::atomic<uint64_t> completed_byte_count{0U};
  };

  // All write() calls must finish before destruction; no new calls may start.
  bool close() noexcept;

  void service_loop() noexcept;

  bool extend_file(uint64_t required_file_size) noexcept;
  bool prepare_memory_block() noexcept;
  bool prepare_memory_blocks(uint64_t desired_mapped_memory_size) noexcept;
  bool finalize_memory_block(uint64_t memory_block_index) noexcept;

  void notify_service_thread() noexcept;

  void report_error(const std::string & error_message);

  lfmm_config_t _config;

  int _fd = -1;

  std::byte * _memory_base = nullptr;
  uint64_t    _file_base = 0U;

  uint64_t _capacity = 0U;
  uint64_t _memory_block_count = 0U;
  uint64_t _memory_block_extension_threshold = 0U;
  uint64_t _file_chunk_extension_threshold = 0U;

  std::unique_ptr<memory_block[]> _memory_blocks;

  std::atomic<uint64_t> _write_offset{0U};
  std::atomic<uint64_t> _mapped_byte_count{0U};

  std::atomic<bool> _failed{false};
  std::atomic<bool> _stop{false};

  uint64_t _file_size = 0U; // service thread only
  uint64_t _mapped_memory_size = 0U; // service thread only
  uint64_t _finalized_memory_block_count = 0U; // service thread only

  std::thread _service_thread;
  mutable std::mutex _mutex;
  std::condition_variable _cv;

  std::vector<std::string> _error_messages;
};
