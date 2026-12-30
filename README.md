# mini-kv

A small in-memory key-value store in C++17, similar in idea to Redis. It limits how many keys it holds, supports expiring keys, and keeps its data after a restart.

## Features

- **O(1) reads and writes on average**, using a hash map and a doubly linked list
- **LRU eviction:** when the store is full, the least recently used key is removed
- **Expiring keys** (`SETEX`)
- **Persistence:** every change is appended to a log file, which is replayed at start
- **Crash recovery:** a half-written record at the end of the log is detected and cut off
- **TCP server** that handles many clients at once

## Build and run

You need CMake 3.14+ and a C++17 compiler.

```bash
cmake -B build
cmake --build build
./build/kv_cli          # type commands directly
```

The server runs on Linux and macOS. On Windows, use WSL.

```bash
./build/kv_server 7878 data.log 10000    # port, log file, maximum number of keys
nc 127.0.0.1 7878                        # connect from another terminal
```

## Commands

| Command | Reply |
| --- | --- |
| `SET name Asha Rao` | `OK` |
| `SETEX otp 60 4821` | `OK` (the key disappears after 60 seconds) |
| `GET name` | `VALUE Asha Rao`, or `NIL` |
| `DEL name` | `1` if removed, `0` if missing |
| `INCR visits` | the new number |
| `TTL otp` | seconds left, `-1` = never expires, `-2` = no such key |
| `SIZE`, `COMPACT`, `PING`, `QUIT` | |

## How it works

```
index_ (hash map)            entries_ (doubly linked list)
"a" ─────────────────────►  [c] ⇄ [a] ⇄ [b]
"b" ───────────────────────────────────►
"c" ───────────────────►   newest      oldest, removed first
```

- `GET` finds the entry through the hash map and moves it to the front of the list.
- One mutex protects the store. Even a read changes the list order, so a reader-writer lock would not help `GET`.
- Evictions are written to the log as deletions. Reads are not logged, so without this a restart could evict a different key.
- `COMPACT` writes a new log with only the live keys, then renames it over the old one.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

The tests include:

- 200,000 random operations compared with a simple version that is slow but easy to trust
- a restart after cutting the log file at every possible byte
- 20 clients sending 10,000 increments in total, with none lost
- killing the server and checking that the data is still there

## Benchmark

`./build/kv_bench` uses 100,000 keys with 100-byte values, on one thread and without the network. On a 2.1 GHz Intel Xeon cloud machine:

| Operation | Operations per second |
| --- | --- |
| `GET` | about 4.9 million |
| `SET`, memory only | about 4.5 million |
| `SET`, with the log | about 0.9 million |

## Limits

- Data survives a crash of the program, but the last writes can be lost in a power cut, because the log is not forced to disk with `fsync`.
- Capacity counts keys, not bytes.
- Expired keys are removed when they are looked up, counted or evicted. No background task removes them.
- There is no login, so the server accepts connections only from the same computer.
