/**
 * Platform.cpp
 * LFMM - Lock-Free Memory Management.
 */

#include "Platform.hpp"

#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <limits>
#include <sys/stat.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace lfmm_platform
{
  uint64_t page_size() noexcept
  {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);

    return static_cast<uint64_t>(info.dwAllocationGranularity);
  }

  int open_file(const std::string & path) noexcept
  {
    int fd = -1;

    return _sopen_s(&fd, path.c_str(), _O_CREAT | _O_TRUNC | _O_RDWR | _O_BINARY, _SH_DENYNO, _S_IREAD | _S_IWRITE) == 0 ? fd : -1;
  }

  bool close_file(int fd) noexcept
  {
    if (fd < 0)
    {
      return true;
    }

    return _close(fd) == 0;
  }

  bool resize_file(int fd, uint64_t byte_count) noexcept
  {
    if (byte_count > static_cast<uint64_t>(std::numeric_limits<__int64>::max()))
    {
      return false;
    }

    return _chsize_s(fd, static_cast<__int64>(byte_count)) == 0;
  }

  void * reserve_address_space(uint64_t byte_count) noexcept
  {
    if (byte_count > static_cast<uint64_t>(std::numeric_limits<SIZE_T>::max()))
    {
      return nullptr;
    }

    return VirtualAlloc(nullptr, static_cast<SIZE_T>(byte_count), MEM_RESERVE, PAGE_NOACCESS);
  }

  bool release_address_space(void * memory_address, uint64_t) noexcept
  {
    if (memory_address == nullptr)
    {
      return true;
    }

    return VirtualFree(memory_address, 0, MEM_RELEASE) != 0;
  }

  bool map_memory_block(int, void * memory_address, uint64_t, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return false;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<SIZE_T>::max()))
    {
      return false;
    }

    return VirtualAlloc(memory_address, static_cast<SIZE_T>(byte_count), MEM_COMMIT, PAGE_READWRITE) == memory_address;
  }

  bool unmap_memory_block(void * memory_address, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return false;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<SIZE_T>::max()))
    {
      return false;
    }

    return VirtualFree(memory_address, static_cast<SIZE_T>(byte_count), MEM_DECOMMIT) != 0;
  }

  bool flush_memory_block(int fd, void * memory_address, uint64_t file_offset, uint64_t byte_count) noexcept
  {
    if (memory_address == nullptr)
    {
      return false;
    }

    if (byte_count > static_cast<uint64_t>(std::numeric_limits<SIZE_T>::max()))
    {
      return false;
    }

    if (file_offset > static_cast<uint64_t>(std::numeric_limits<__int64>::max()))
    {
      return false;
    }

    if (_lseeki64(fd, static_cast<__int64>(file_offset), SEEK_SET) < 0)
    {
      return false;
    }

    const char * source_address = static_cast<const char *>(memory_address);

    while (byte_count != 0U)
    {
      unsigned chunk_byte_count = static_cast<unsigned>(byte_count > (1ULL << 20) ? (1ULL << 20) : byte_count);
      int written_byte_count = _write(fd, source_address, chunk_byte_count);

      if (written_byte_count <= 0)
      {
        return false;
      }

      source_address += written_byte_count;
      byte_count -= static_cast<uint64_t>(written_byte_count);
    }

    return _commit(fd) == 0;
  }
}
