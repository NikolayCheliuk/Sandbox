#include "LFMM.hpp"
#include "Platform.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char * argv[])
{
  std::string path = "lfmm_smoke_test.log";

  size_t thread_count = 1U;
  size_t message_count = 10000U;

  const size_t max_thread_count = 32U;

  auto parse_number = [](const std::string & argument, size_t & value)
  {
    auto result = std::from_chars(
      argument.data(),
      argument.data() + argument.size(),
      value);

    return result.ec == std::errc{} &&
           result.ptr == argument.data() + argument.size() &&
           value != 0U;
  };

  auto print_usage = [&]()
  {
    std::cout
      << "Usage: " << argv[0] << " [options]\n"
      << '\n'
      << "Options:\n"
      << "  -t, --threads   <count>  Worker thread count (1-32, default: 1)\n"
      << "  -n, --messages  <count>  Messages per thread (default: 10000)\n"
      << "  -f, --file      <path>   Output file (default: lfmm_smoke_test.log)\n"
      << "  -h, --help              Show this help message\n";
  };

  // Parse command-line arguments.

  for (int argument_index = 1; argument_index < argc; ++argument_index)
  {
    const std::string argument = argv[argument_index];

    if (argument == "-h" || argument == "--help")
    {
      print_usage();

      return 0;
    }

    if (argument != "-t" && argument != "--threads" &&
        argument != "-n" && argument != "--messages" &&
        argument != "-f" && argument != "--file")
    {
      std::cerr << "Unknown argument: " << argument << '\n';

      return 1;
    }

    if (argument_index + 1 >= argc)
    {
      std::cerr << "Missing value for " << argument << '\n';

      return 1;
    }

    const std::string value = argv[++argument_index];

    if (argument == "-t" || argument == "--threads")
    {
      if (!parse_number(value, thread_count) ||
          thread_count > max_thread_count)
      {
        std::cerr << "Thread count must be between 1 and "
                  << max_thread_count << '\n';

        return 1;
      }
    }
    else if (argument == "-n" || argument == "--messages")
    {
      if (!parse_number(value, message_count))
      {
        std::cerr << "Invalid message count\n";

        return 1;
      }
    }
    else if (argument == "-f" || argument == "--file")
    {
      if (value.empty())
      {
        std::cerr << "File path must not be empty\n";

        return 1;
      }

      path = value;
    }
  }

  if (message_count > std::numeric_limits<size_t>::max() / thread_count)
  {
    std::cerr << "Total message count overflow\n";

    return 1;
  }

  const size_t total_message_count = thread_count * message_count;

  std::atomic<bool> failed{false};

  std::vector<std::string> expected_messages;
  std::vector<std::string> actual_messages;

  expected_messages.reserve(total_message_count);
  actual_messages.reserve(total_message_count);

  auto make_message = [](size_t thread_index, size_t message_index)
  {
    return "Thread " + std::to_string(thread_index) +
           ": Log message No " + std::to_string(message_index);
  };

  // Generate expected messages.

  uint64_t expected_byte_count = 0U;

  for (size_t thread_index = 0; thread_index < thread_count; ++thread_index)
  {
    for (size_t message_index = 0; message_index < message_count; ++message_index)
    {
      std::string message = make_message(thread_index, message_index);

      const uint64_t byte_count = message.size() + 1U;

      if (byte_count > std::numeric_limits<uint64_t>::max() - expected_byte_count)
      {
        std::cerr << "Expected file size overflow\n";

        return 1;
      }

      expected_byte_count += byte_count;

      expected_messages.push_back(std::move(message));
    }
  }

  // Configure LFMM.

  lfmm_config_t config;

  config.memory_block_size = lfmm_platform::page_size();
  config.file_chunk_size = config.memory_block_size * 2U;

  const uint64_t memory_block_count =
    expected_byte_count / config.memory_block_size +
    (expected_byte_count % config.memory_block_size != 0U ? 1U : 0U);

  const uint64_t max_memory_block_count =
    static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) /
    config.memory_block_size;

  if (memory_block_count >= max_memory_block_count)
  {
    std::cerr << "File size exceeds supported capacity\n";

    return 1;
  }

  config.max_file_size = (memory_block_count + 1U) * config.memory_block_size;
  config.max_address_space_size = config.max_file_size;

  std::cout << "File:                " << path << '\n';
  std::cout << "Thread count:        " << thread_count << '\n';
  std::cout << "Messages per thread: " << message_count << '\n';
  std::cout << "Total message count: " << total_message_count << '\n';
  std::cout << "Memory block size:   " << config.memory_block_size << '\n';
  std::cout << "File chunk size:     " << config.file_chunk_size << '\n';
  std::cout << "Maximum file size:   " << config.max_file_size << '\n';
  std::cout << '\n';

  // Write messages concurrently.

  {
    lfmm writer(path, config);

    std::vector<std::thread> threads;
    threads.reserve(thread_count);

    for (size_t thread_index = 0; thread_index < thread_count; ++thread_index)
    {
      threads.emplace_back([&, thread_index]()
      {
        for (size_t message_index = 0; message_index < message_count; ++message_index)
        {
          std::string message = make_message(thread_index, message_index) + "\n";

          if (writer.write(message.data(), message.size()) != lfmm_result::success)
          {
            failed.store(true, std::memory_order_relaxed);

            return;
          }
        }
      });
    }

    for (std::thread & thread : threads)
    {
      thread.join();
    }
  }

  if (failed.load(std::memory_order_relaxed))
  {
    std::cerr << "TEST FAILED: Write operation failed\n";

    return 1;
  }

  // Read actual messages.

  std::ifstream file(path, std::ios::binary);

  if (!file)
  {
    std::cerr << "Cannot open " << path << '\n';

    return 1;
  }

  std::string message;
  uint64_t actual_byte_count = 0U;

  while (std::getline(file, message))
  {
    actual_byte_count += message.size() + (file.eof() ? 0U : 1U);

    actual_messages.push_back(message);
  }

  // Compare messages independently of their order.

  std::sort(expected_messages.begin(), expected_messages.end());
  std::sort(actual_messages.begin(), actual_messages.end());

  std::cout << "Expected messages: " << expected_messages.size() << '\n';
  std::cout << "Actual messages:   " << actual_messages.size() << '\n';
  std::cout << "Expected size:     " << expected_byte_count << '\n';
  std::cout << "Actual size:       " << actual_byte_count << '\n';

  if (file.bad() ||
      actual_byte_count != expected_byte_count ||
      actual_messages != expected_messages)
  {
    std::cerr << "TEST FAILED: File content mismatch\n";

    return 1;
  }

  std::cout << "TEST PASSED\n";

  return 0;
}
