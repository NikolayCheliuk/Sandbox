/**
 * LFMM.cpp
 * LFMM - Lock-Free Memory Management.
 */

#include "LFMM.hpp"

#include "Platform.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace
{
  uint64_t round_down(uint64_t value, uint64_t alignment)
  {
    return (value / alignment) * alignment;
  }

  uint64_t round_up(uint64_t value, uint64_t alignment)
  {
    return value / alignment * alignment + (value % alignment != 0U ? alignment : 0U);
  }

  bool valid_fraction(double fraction)
  {
    return fraction >= 0.0 && fraction <= 1.0;
  }
}

/**
 * Public API
 */

lfmm::lfmm(const std::string & path, lfmm_config_t config) :
  _config(config)
{
  const uint64_t page_size = lfmm_platform::page_size();

  if (page_size == 0U)
  {
    throw std::runtime_error("Invalid page size (page_size == 0U)");
  }
  else if (config.memory_block_size == 0U)
  {
    throw std::invalid_argument("Invalid memory block size (config.memory_block_size)");
  }
  else if (config.memory_block_size % page_size != 0U)
  {
    throw std::invalid_argument("memory block size must be page-aligned");
  }
  else if (config.file_chunk_size == 0U)
  {
    throw std::invalid_argument("Invalid file chunk size (config.file_chunk_size == 0U)");
  }
  else if (config.file_chunk_size % page_size != 0U)
  {
    throw std::invalid_argument("File chunk size must be page-aligned");
  }
  else if (!valid_fraction(config.memory_block_extension_threshold_factor))
  {
    throw std::invalid_argument("Invalid memory_block threshold");
  }
  else if (!valid_fraction(config.file_chunk_extension_threshold_factor))
  {
    throw std::invalid_argument("Invalid file chunk threshold");
  }
  else if (config.max_address_space_size == 0U)
  {
    throw std::invalid_argument("Invalid maximum address space size (config.max_address_space_size == 0U)");
  }
  else if (config.max_file_size == 0U)
  {
    throw std::invalid_argument("Invalid maximum file size (config.max_file_size == 0U)");
  }
  else if (config.max_address_space_size > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
  {
    throw std::invalid_argument("Maximum address space size exceeds size_t");
  }
  else if (config.max_file_size > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
  {
    throw std::invalid_argument("Maximum file size exceeds int64_t");
  }
  else
  {
    // Configuration is valid.
  }

  _capacity = round_down(std::min(config.max_address_space_size, config.max_file_size), config.memory_block_size);

  if (_capacity == 0U)
  {
    throw std::invalid_argument("lfmm capacity smaller than one memory block");
  }

  _memory_block_extension_threshold = static_cast<uint64_t>(config.memory_block_size * config.memory_block_extension_threshold_factor);
  _file_chunk_extension_threshold = static_cast<uint64_t>(std::min(config.file_chunk_size, _capacity) * config.file_chunk_extension_threshold_factor);

  _memory_block_count = _capacity / config.memory_block_size;
  _memory_blocks.reset(new memory_block[static_cast<size_t>(_memory_block_count)]);

  _fd = lfmm_platform::open_file(path);

  if (_fd < 0)
  {
    throw std::runtime_error("Cannot open lfmm output file");
  }

  _memory_base = static_cast<std::byte *>(lfmm_platform::reserve_address_space(_capacity));

  if (_memory_base == nullptr)
  {
    lfmm_platform::close_file(_fd);
    throw std::runtime_error("Cannot reserve lfmm virtual address range");
  }

  // Map first memory block before any worker is allowed to write.
  bool memory_block_prepared = prepare_memory_block();

  if (memory_block_prepared == false)
  {
    lfmm_platform::release_address_space(_memory_base, _capacity);
    lfmm_platform::close_file(_fd);
    throw std::runtime_error("Cannot prepare initial lfmm memory block");
  }

  try
  {
    _service_thread = std::thread(&lfmm::service_loop, this);
  }
  catch (...)
  {
    lfmm_platform::release_address_space(_memory_base, _capacity);
    lfmm_platform::close_file(_fd);
    throw;
  }
}


lfmm::~lfmm()
{
  close();
}


lfmm_result lfmm::write(const void * data, size_t byte_count) noexcept
{
  if (data == nullptr)
  {
    return lfmm_result::null_ptr;
  }

  if (byte_count == 0U)
  {
    return lfmm_result::invalid_argument;
  }

  if (_stop.load(std::memory_order_relaxed))
  {
    return lfmm_result::closed;
  }

  if (_failed.load(std::memory_order_relaxed))
  {
    return lfmm_result::storage_error;
  }

  // Reserve a unique range first, then validate its bounds.
  // Failed reservations intentionally advance the monotonic counter.

  const uint64_t write_begin = _write_offset.fetch_add(static_cast<uint64_t>(byte_count), std::memory_order_relaxed);

  if (write_begin > _capacity || static_cast<uint64_t>(byte_count) > _capacity - write_begin)
  {
    return lfmm_result::address_space_exhausted;
  }
  else
  {
    // The reserved range is within the configured capacity.
  }

  const uint64_t write_end = write_begin + static_cast<uint64_t>(byte_count);

  // Usually already prepared. Slow path waits without taking a mutex.

  while (_mapped_byte_count.load(std::memory_order_acquire) < write_end)
  {
    if (_failed.load(std::memory_order_relaxed))
    {
      return lfmm_result::storage_error;
    }

    notify_service_thread();
    std::this_thread::yield();
  }

  // Data is being written at this point of time.

  std::memcpy(_memory_base + write_begin, data, byte_count);

  // Publish the number of completed bytes for each affected memory block.

  uint64_t memory_position = write_begin;

  while (memory_position < write_end)
  {
    uint64_t memory_block_index = memory_position / _config.memory_block_size;
    uint64_t completed_byte_count = std::min(write_end - memory_position, _config.memory_block_size - memory_position % _config.memory_block_size);

    // Last access to this memory block by this worker. acq_rel forms the RMW chain.
    uint64_t previous_completed_byte_count = _memory_blocks[static_cast<size_t>(memory_block_index)].completed_byte_count.fetch_add(completed_byte_count, std::memory_order_acq_rel);

    if (previous_completed_byte_count + completed_byte_count == _config.memory_block_size)
    {
      // Notify the service thread that the memory_block is ready for flushing.
      notify_service_thread();
    }

    memory_position += completed_byte_count;
  }

  // Wake the service when a preparation threshold has been reached.
  uint64_t mapped_byte_count = _mapped_byte_count.load(std::memory_order_relaxed);

  if (mapped_byte_count < _capacity && write_end >= mapped_byte_count - _config.memory_block_size + _memory_block_extension_threshold)
  {
    notify_service_thread();
  }

  return lfmm_result::success;
}


uint64_t lfmm::reserved_byte_count() const noexcept
{
  return _write_offset.load(std::memory_order_relaxed);
}


std::vector<std::string> lfmm::errors() const
{
  std::lock_guard<std::mutex> lock(_mutex);

  return _error_messages;
}

/**
 * Private API
 */

bool lfmm::close() noexcept
{
  // Contract: all write() calls must have completed,
  // and no new write() calls may occur during or after close().

  _stop.store(true, std::memory_order_release);
  notify_service_thread();

  if (_service_thread.joinable())
  {
    _service_thread.join();
  }

  bool failed = _failed.load(std::memory_order_relaxed);

  uint64_t used_byte_count = std::min(_write_offset.load(std::memory_order_relaxed), _capacity);
  uint64_t used_full_memory_block_count = used_byte_count / _config.memory_block_size;
  uint64_t partial_memory_block_used_byte_count = used_byte_count % _config.memory_block_size;

  // All full blocks must have been finalized by the service thread.
  if (!failed && _finalized_memory_block_count != used_full_memory_block_count)
  {
    report_error("Incomplete full memory_block finalization");
    failed = true;
  }

  // Validate the final partial memory block.
  if (!failed && partial_memory_block_used_byte_count != 0U)
  {
    uint64_t memory_block_index = used_full_memory_block_count;

    if (_memory_blocks[static_cast<size_t>(memory_block_index)].completed_byte_count.load(std::memory_order_acquire) != partial_memory_block_used_byte_count)
    {
      report_error("Incomplete final memory block at close");
      failed = true;
    }
  }

  // Flush all remaining mapped blocks containing reserved data.
  // Continue flushing even if a previous operation has failed.
  uint64_t mapped_memory_block_count = _mapped_memory_size / _config.memory_block_size;
  uint64_t used_memory_block_count = used_full_memory_block_count + (partial_memory_block_used_byte_count != 0U ? 1U : 0U);
  uint64_t flush_end_memory_block_index = std::min(mapped_memory_block_count, used_memory_block_count);

  for (uint64_t memory_block_index = _finalized_memory_block_count; memory_block_index < flush_end_memory_block_index; ++memory_block_index)
  {
    uint64_t memory_offset = memory_block_index * _config.memory_block_size;
    void * memory_address = _memory_base + memory_offset;
    uint64_t file_offset = _file_base + memory_offset;
    uint64_t flush_byte_count = std::min(used_byte_count - memory_offset, _config.memory_block_size);

    bool flushed = lfmm_platform::flush_memory_block(_fd, memory_address, file_offset, flush_byte_count);

    if (!flushed)
    {
      report_error("Block flush failed at close");

      failed = true;
    }
  }

  // Remove the unused tail even after a flush failure. This is an upper
  // bound on written data, not a guarantee of a contiguous valid stream.
  uint64_t final_file_size = _file_base + std::min(_mapped_memory_size, used_byte_count);
  bool resized = lfmm_platform::resize_file(_fd, final_file_size);

  if (!resized)
  {
    report_error("Final file truncation failed");

    failed = true;
  }

  lfmm_platform::release_address_space(_memory_base, _capacity);
  _memory_base = nullptr;

  lfmm_platform::close_file(_fd);
  _fd = -1;

  return !failed;
}


void lfmm::service_loop() noexcept
{
  while (!_failed.load(std::memory_order_relaxed))
  {
    bool stop = _stop.load(std::memory_order_acquire);
    uint64_t reserved_byte_count = _write_offset.load(std::memory_order_relaxed);
    uint64_t used_byte_count = std::min(reserved_byte_count, _capacity);


    if (!stop)
    {
      // Prepare new memory blocks if needed.

      uint64_t used_memory_block_end = round_up(used_byte_count, _config.memory_block_size);
      uint64_t desired_mapped_memory_size = (used_memory_block_end < _capacity) ? used_memory_block_end + _config.memory_block_size : _capacity;
      uint64_t memory_block_extension_offset = _mapped_memory_size - _config.memory_block_size + _memory_block_extension_threshold;

      if (used_byte_count >= memory_block_extension_offset && _mapped_memory_size < _capacity)
      {
        if (!prepare_memory_blocks(desired_mapped_memory_size))
        {
          break;
        }
      }

      // Grow the file if needed.

      if (_file_size < _capacity)
      {
        uint64_t file_chunk_extension_offset = _file_size - _config.file_chunk_size + _file_chunk_extension_threshold;

        if (used_byte_count >= file_chunk_extension_offset)
        {
          // Limit file growth to the remaining capacity, which may be smaller than the growth size.
          uint64_t required_file_size = _file_size + std::min(_config.file_chunk_size, _capacity - _file_size);

          if (!extend_file(required_file_size))
          {
            break;
          }
        }
      }
    }

    // Finalize at most one memory block before rechecking resource availability.

    if (_finalized_memory_block_count < _mapped_memory_size / _config.memory_block_size)
    {
      uint64_t memory_block_index = _finalized_memory_block_count;
      uint64_t memory_block_end = (memory_block_index + 1) * _config.memory_block_size;

      if (used_byte_count >= memory_block_end && _memory_blocks[static_cast<size_t>(memory_block_index)].completed_byte_count.load(std::memory_order_acquire) == _config.memory_block_size)
      {
        if (!finalize_memory_block(memory_block_index))
        {
          return;
        }

        ++_finalized_memory_block_count;

        continue;
      }
    }

    if (stop)
    {
      break;
    }

    std::unique_lock<std::mutex> lock(_mutex);
    _cv.wait_for(lock, std::chrono::milliseconds(2));
  }
}


bool lfmm::extend_file(uint64_t required_file_size) noexcept
{
  uint64_t remainder = required_file_size % _config.file_chunk_size;
  uint64_t extension = remainder != 0U ? _config.file_chunk_size - remainder : 0U;
  uint64_t new_file_size = required_file_size + std::min(extension, _capacity - required_file_size);

  bool file_resized = lfmm_platform::resize_file(_fd, new_file_size);

  if (!file_resized)
  {
    report_error("File extension failed");

    return false;
  }

  _file_size = new_file_size;

  return true;
}


bool lfmm::prepare_memory_block() noexcept
{
  uint64_t required_mapped_memory_size = _mapped_memory_size + _config.memory_block_size;

  if (required_mapped_memory_size > _file_size)
  {
    bool file_extended = extend_file(required_mapped_memory_size);

    if (!file_extended)
    {
      return false;
    }
  }

  bool memory_block_mapped = lfmm_platform::map_memory_block(_fd, _memory_base + _mapped_memory_size, _mapped_memory_size, _config.memory_block_size);

  if (!memory_block_mapped)
  {
    report_error("Block mapping failed");

    return false;
  }

  _mapped_memory_size += _config.memory_block_size;
  _mapped_byte_count.store(_mapped_memory_size, std::memory_order_release);

  return true;
}


bool lfmm::prepare_memory_blocks(uint64_t desired_mapped_memory_size) noexcept
{
  desired_mapped_memory_size = std::min(round_up(std::min(desired_mapped_memory_size, _capacity), _config.memory_block_size), _capacity);

  while (_mapped_memory_size < desired_mapped_memory_size)
  {
    if (!prepare_memory_block())
    {
      return false;
    }
  }

  return true;
}


bool lfmm::finalize_memory_block(uint64_t memory_block_index) noexcept
{
  uint64_t memory_offset = memory_block_index * _config.memory_block_size;
  void * memory_address = _memory_base + memory_offset;
  uint64_t file_offset = _file_base + memory_offset;

  bool memory_block_flushed = lfmm_platform::flush_memory_block(_fd, memory_address, file_offset, _config.memory_block_size);

  if (!memory_block_flushed)
  {
    report_error("Block flush failed");

    return false;
  }

  bool memory_block_unmapped = lfmm_platform::unmap_memory_block(memory_address, _config.memory_block_size);

  if (!memory_block_unmapped)
  {
    report_error("Block unmapping failed");

    return false;
  }

  return true;
}


void lfmm::report_error(const std::string & error_message)
{
  {
    std::lock_guard<std::mutex> lock(_mutex);
    _error_messages.push_back(error_message);
  }

  _failed.store(true, std::memory_order_relaxed);
}


void lfmm::notify_service_thread() noexcept
{
  _cv.notify_one();
}
