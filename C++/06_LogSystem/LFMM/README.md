# LFMM — contiguous mmap logging prototype

C++17. Linux uses real `mmap`, `ftruncate`, `msync`. Windows has an **optional mock**
platform backend (`VirtualAlloc` + explicit file writes during mock flush). The mock
checks algorithmic behavior; it is not a performance or persistence substitute for Linux.

## Build

Linux (real backend):

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Windows / MSVC (mock backend):

```powershell
cmake -S . -B build -DLFMM_USE_MOCKS=ON -DBUILD_TESTING=ON
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

When included by Sandbox with `add_subdirectory`, set `LFMM_USE_MOCKS` at the top level.

## Usage

```cpp
lfmm_config_t config;
config.memory_block_size = 16ULL * 1024 * 1024;
config.file_chunk_size = 64ULL * 1024 * 1024;
config.memory_block_extension_threshold_factor = 0.5;
{
  lfmm writer("output.bin", config);
  lfmm_result result = writer.write(data, size);
  // Ensure all write() calls have completed before destruction.
}
```

## Architecture

- Reserves a contiguous virtual address range (up to the smaller configured file/VA limit).
- Each writer uses a single `atomic<uint64_t>::fetch_add` for unique offsets.
- Worker copies into contiguous mapped memory and increments per-block `completed_byte_count`
  via `fetch_add(acq_rel)` as its **last access** to each affected memory block.
- Block index = `offset / memory_block_size`; metadata is allocated once and never relocated.
- Service thread proactively extends the file and maps blocks at configurable thresholds.
- If service lags, a writer waits for the mapped boundary on a slow path (no mutex).
- Service flushes and replaces completed full mappings with `PROT_NONE` reservations.
- Private `close()` joins the service thread, attempts best-effort flush of remaining mapped reserved ranges, and truncates to the smaller of the mapped and bounded reserved byte counts. On errors this is only an upper bound, not a verified logical end. The destructor does not expose the close result.

- `errors()` returns a mutex-protected snapshot of registered error messages in registration order.
  Best-effort cleanup records subsequent operation failures without overwriting earlier errors.
  Normal validation is skipped after a prior failure; write result codes are not automatically logged.

## Scope and limitations

- **All write() calls must finish before destruction; no new calls may start.**
- Output file is truncated on construction. This is a raw byte stream, without records.
- This is a prototype, not crash recovery or transactional storage.
- On mapping/flush failure, writers may return `storage_error`; no retry/recovery.
- On capacity exhaustion, `fetch_add` continues to increase; after theoretical uint64
  wraparound correctness is not guaranteed. No rollback is attempted.
- Block sizes and file chunk sizes must be multiples of the platform page size
  (Windows mock uses allocation granularity, usually 64 KiB).
- The mock uses a shared file descriptor only from the service thread and at shutdown.
- Linux `msync(MS_SYNC)` alone does not guarantee all filesystem metadata durability.
- Error registration allocates memory; allocation failure in a `noexcept` path can terminate the process.
- Errors registered during destruction cannot be retrieved from the destroyed object.
- The test checks concurrent writes and cross-block data integrity; it is not a benchmark.

## Terminology and tests

- `memory_block_size`: unit of mapping and finalization.
- `file_chunk_size`: unit of file extension (the last chunk may be shorter).
- `memory_block_extension_threshold_factor` and `file_chunk_extension_threshold_factor`: proactive preparation thresholds.

`LFMMTest` checks concurrent writes, per-writer message counts, capacity exhaustion,
empty streams, rejected reservations and cross-block writes.
`LFMMSmokeTest` writes 10,000 numbered text lines, destroys the writer and compares
all file bytes with the expected stream. Both are registered with CTest.
The smoke test leaves `lfmm_smoke_test.log` in its working directory (the build
directory when run through CTest). Open it in a text editor to inspect the output.

A rejected reservation may leave an unwritten tail; exact logical truncation in
that case is not guaranteed. Linux mapping failures and Windows mock behavior
require separate platform-specific failure testing.
