/**
 * LFMMTest.cpp
 * LFMM - Lock-Free Memory Management.
 */

#include "LFMM.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
  void require(bool condition)
  {
    if (!condition)
    {
      std::abort();
    }
  }

  constexpr size_t thread_count = 4;
  constexpr size_t message_count = 300;
  constexpr size_t message_byte_count = 317;
}

int main()
{
  lfmm_config_t config;

  config.memory_block_size = 65536;
  config.file_chunk_size = 131072;
  config.max_file_size = 65536 * 16ULL;
  config.max_address_space_size = config.max_file_size;
  config.memory_block_extension_threshold_factor = 0.5;
  config.file_chunk_extension_threshold_factor = 0.5;

  const std::string path = "lfmm_test_output.bin";

  {
    lfmm writer(path, config);
    std::array<std::thread, thread_count> workers;

    for (size_t thread_index = 0; thread_index < thread_count; ++thread_index)
    {
      workers[thread_index] = std::thread([&writer, thread_index]()
      {
        std::array<char, message_byte_count> payload{};
        payload.fill(static_cast<char>('A' + thread_index));

        for (size_t message_index = 0; message_index < message_count; ++message_index)
        {
          lfmm_result result = writer.write(payload.data(), payload.size());

          if (result != lfmm_result::success)
          {
            std::abort();
          }
        }
      });
    }

    for (auto & worker : workers)
    {
      worker.join();
    }

    require(writer.reserved_byte_count() == thread_count * message_count * message_byte_count);
    require(writer.errors().empty());
  }

  std::ifstream input_file(path, std::ios::binary | std::ios::ate);

  require(input_file.good());
  require(static_cast<uint64_t>(input_file.tellg()) == thread_count * message_count * message_byte_count);
  input_file.seekg(0);
  std::vector<char> contents(thread_count * message_count * message_byte_count);
  input_file.read(contents.data(), static_cast<std::streamsize>(contents.size()));

  require(input_file.good());
  std::array<size_t, thread_count> received_message_counts{};

  for (size_t message_index = 0; message_index < contents.size(); message_index += message_byte_count)
  {
    char expected_byte = contents[message_index];

    require(expected_byte >= 'A' && expected_byte < static_cast<char>('A' + thread_count));
    ++received_message_counts[static_cast<size_t>(expected_byte - 'A')];

    for (size_t byte_index = 1; byte_index < message_byte_count; ++byte_index)
    {
      require(contents[message_index + byte_index] == expected_byte);
    }
  }


  for (size_t received_message_count : received_message_counts)
  {
    require(received_message_count == message_count);
  }

  // Capacity exhaustion must reject the write, even though fetch_add advances the counter.
  {
    lfmm_config_t limited_config = config;
    limited_config.max_file_size = limited_config.memory_block_size;
    limited_config.max_address_space_size = limited_config.memory_block_size;

    lfmm writer("lfmm_capacity_test.bin", limited_config);
    std::vector<char> payload(static_cast<size_t>(limited_config.memory_block_size), 'X');

    if (writer.write(payload.data(), payload.size()) != lfmm_result::success)
    {
      return 2;
    }

    if (writer.write(payload.data(), 1) != lfmm_result::address_space_exhausted)
    {
      return 3;
    }

    if (writer.reserved_byte_count() != limited_config.memory_block_size + 1)
    {
      return 4;
    }
  }

  // An empty stream must remove all preallocation.
  {
    {
      lfmm writer("lfmm_empty_test.bin", config);
    }

    std::ifstream empty_file("lfmm_empty_test.bin", std::ios::binary | std::ios::ate);
    require(empty_file.good());
    require(empty_file.tellg() == 0);
  }

  // A rejected reservation can leave the reserved boundary beyond mapped memory.
  {
    {
      lfmm writer("lfmm_rejected_test.bin", config);
      const char payload = 'R';
      require(writer.write(&payload, 1U) == lfmm_result::success);
      require(writer.write(&payload, static_cast<size_t>(config.max_file_size)) == lfmm_result::address_space_exhausted);
    }

    std::ifstream rejected_file("lfmm_rejected_test.bin", std::ios::binary | std::ios::ate);
    require(rejected_file.good());
    require(rejected_file.tellg() >= 1);
    require(static_cast<uint64_t>(rejected_file.tellg()) <= config.max_file_size);
    rejected_file.seekg(0);
    require(rejected_file.get() == 'R');
  }

  // One message can span several blocks, including a partial final memory_block.
  {
    std::vector<char> payload(static_cast<size_t>(config.memory_block_size * 2 + 123), 'Q');

    {
      lfmm writer("lfmm_boundary_test.bin", config);

      if (writer.write(payload.data(), payload.size()) != lfmm_result::success)
      {
        return 5;
      }
    }

    std::ifstream input_file("lfmm_boundary_test.bin", std::ios::binary | std::ios::ate);

    if (!input_file || static_cast<uint64_t>(input_file.tellg()) != payload.size())
    {
      return 6;
    }

    input_file.seekg(0);
    std::vector<char> readback_data(payload.size());
    input_file.read(readback_data.data(), static_cast<std::streamsize>(readback_data.size()));

    if (readback_data != payload)
    {
      return 7;
    }
  }

  std::cout << "lfmm tests passed\n";

  return 0;
}
