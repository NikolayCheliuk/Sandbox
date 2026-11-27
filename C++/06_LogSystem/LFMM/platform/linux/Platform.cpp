/**
 * Platform.cpp
 * LFMM - Lock-Free Memory Management.
 */

#include "Platform.hpp"

#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

namespace lfmm_platform
{
  uint64_t page_size() noexcept
  {
    long system_page_size = ::sysconf(_SC_PAGESIZE);

    return system_page_size > 0 ? static_cast<uint64_t>(system_page_size) : 0U;
  }

  int open_file(const std::string & path) noexcept
  {
    return ::open(path.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
  }

  bool close_file(int fd) noexcept
  {
    if (fd < 0)
    {
      return true;
    }

    return ::close(fd) == 0;
  }

  bool resize_file(int fd, uint64_t byte_count) noexcept
  {
    if (byte_count > static_cast<uint64_t>(std::numeric_limits<off_t>::max()))
    {
      return false;
    }

    return ::ftruncate(fd, static_cast<off_t>(byte_count)) == 0;
  }

  void * reserve_address_space(uint64_t byte_count) noexcept
  {
    if (byte_count > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
    {
      return nullptr;
    }

    void * memory_address = ::mmap(nullptr, static_cast<size_t>(byte_count), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    return memory_address == MAP_FAILED ? nullptr : memory_address;
  }

  bool release_address_space(void * memory_address, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return true;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
    {
      return false;
    }

    return ::munmap(memory_address, static_cast<size_t>(byte_count)) == 0;
  }

  bool map_memory_block(int fd, void * memory_address, uint64_t file_offset, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return false;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
    {
      return false;
    }

    if (file_offset > static_cast<uint64_t>(std::numeric_limits<off_t>::max()))
    {
      return false;
    }

    return ::mmap(memory_address, static_cast<size_t>(byte_count), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, static_cast<off_t>(file_offset)) == memory_address;
  }

  bool unmap_memory_block(void * memory_address, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return false;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
    {
      return false;
    }

    // Atomically replace the mapping with an inaccessible reservation.
    return ::mmap(memory_address, static_cast<size_t>(byte_count), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == memory_address;
  }

  bool flush_memory_block(int, void * memory_address, uint64_t, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return false;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
    {
      return false;
    }

    return ::msync(memory_address, static_cast<size_t>(byte_count), MS_SYNC) == 0;
  }
}
