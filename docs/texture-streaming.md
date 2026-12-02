# Texture streaming budgets and shutdown

`TextureStreamer` owns one CPU worker. All public calls belong to its owner
thread, normally the main thread. The renderer and GPU context stay on that
thread. Stop the streamer before remounting/unmounting the process-wide VFS.
`ResourceManager::Clear` and `ForgetProjectAssets` do this automatically.

## Admission and memory

Defaults: 64 outstanding requests, 4096 bytes per key/path, 16 MiB encoded
input, 8192 per dimension, 16 MiB decoded RGBA, 64 MiB stb allocations, and a
256 MiB CPU buffer budget. Outstanding includes queued, active, ready and
currently consumed results. Fixed completion slots are allocated before the
worker starts; publishing a failed decode needs no allocation.

The worker reserves `2*InputBytes + DecoderBytes + 4*DecodedBytes` before
starting a job. This covers packed stored/expanded data, capped stb allocations
(including overlapping reallocations), RGBA copies and alpha-bleed scratch.
After decoding, only the resulting RGBA bytes remain charged. Ready results
and the result being uploaded stay charged until their pixels are destroyed.
The worker sleeps when the next reservation does not fit. `TextureStreamingStats`
reports reservations/live result bytes and their high-water mark, not process
RSS. Bounded slot/string metadata, allocator bookkeeping, thread stack and fixed
SPAK inflate state are additional overhead, independent of scene size.

Disk size and SPAK stored/expanded entry sizes are checked before allocation.
Image dimensions and overflow-safe RGBA size are checked before pixel decoding.
The stb allocator enforces its separate scratch cap, including allocation
headers. Synchronous `DecodeImageFile` retains the previous large-image behavior;
it does not use these asynchronous admission limits.

`Enqueue` returns false when full or metadata is oversized. `GetTextureAsync`
returns `nullptr` on admission failure before creating a cached placeholder;
callers must retry after a later pump. No unbounded deferred retry list exists.
Accepted decode failures retain their placeholder and clear `Pending`.
Cached materials retry missing texture pointers through a round-robin pass over
the existing material cache: at most `pump.Results` materials (six maps each)
within the remaining soft time budget. No full-cache scan or retry queue is used.
Direct API callers remain responsible for retrying rejected requests.

## Work per frame and failures

`ConfigureTextureStreaming(limits, pump)` requires zero pending requests and
valid positive limits. The upload byte budget must fit the maximum decoded
image, preventing permanent head-of-line starvation. Defaults per pump are
16 MiB of source RGBA, 8 results (including failures), and 2 ms. Checks occur
before each result. The time limit is soft: one synchronous driver upload and
subsequent VRAM eviction cannot be preempted. This is not a hard frame deadline.
GPU staging/VRAM and generated mip storage are outside the CPU decode budget.

Decoder/allocation exceptions, including unknown exceptions, become failure
results. Consumer exceptions release the consumed buffer before propagating;
`ResourceManager` catches upload failures and proceeds within the pump budget.
Failed replacement preserves the old texture and its accounting. Recursive
pumps and stopping inside a consumer are diagnosed; retaining result references
or destroying the streamer from its consumer is forbidden.

`Stop` cancels queued/ready work and joins only the current decode, including
when the worker is waiting for budget space. It never drains the backlog.
Current codec execution and OS file I/O are not forcibly interrupted, so there
is no hard shutdown deadline. A later enqueue starts a fresh worker.

## Regression checks

Build `sage_streaming_tests` and run
`ctest --test-dir build/stage3-consumer -R sage_streaming_tests --output-on-failure`
in the configured external consumer fixture. The same target is registered by
the normal engine tests. It includes existing pack/resource tests and streaming
checks for CPU reservations/backpressure, byte/count/time limits, real worker
allocation exceptions, limited decoding, SPAK input, upload failures, cancellation
of 4096 queued requests, active-decode shutdown, restart project reset and cached-material retries.
These deterministic checks do not measure large-game RSS, OOM or GPU latency.
