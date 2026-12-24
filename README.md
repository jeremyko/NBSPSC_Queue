# NBSPSC_Queue
Non Blocking Single Producer Single Consumer queue using a fixed-size ring buffer.
Header only (`NBSPSC_Queue.hpp`), C++11.

## usage
Exactly one thread may push, and exactly one thread may pop.

```cpp
#include "NBSPSC_Queue.hpp"
#include <string>

struct Message {
    int         id;
    std::string text;
};

NBSPSC_Queue<Message, 1024> queue;   // holds exactly 1024 elements

// producer (recommended) : zero copy, fill the slot in place
Message* slot;
if (queue.PreparePush(&slot) == QUEUE_OK) {
    slot->id   = 1;                  // a slot is reused: set every field
    slot->text = "hello";
    queue.CommitPush();              // now visible to the consumer
}

// producer : for compatibility with the existing usage. One copy, or one move.
// Prefer PreparePush / CommitPush where possible.
Message message = {2, "world"};
queue.Push(message);                 // QUEUE_OK or QUEUE_FULL
queue.Push(std::move(message));      // message is untouched if QUEUE_FULL

// consumer : zero copy, read the slot in place
Message* data;
if (queue.Pop(&data) == QUEUE_OK) {
    Use(*data);
    queue.CommitPop();               // data must not be used after this
}
```

- `T` must be default constructible. Move-only types are supported.
- Slots stay alive and are reused, so buffers owned by `T` (such as the one of a
  `std::string`) are recycled. A consumed element therefore keeps its resources
  until the slot is overwritten; move the value out before `CommitPop()` to
  release them earlier.
- With C++11/14, a queue created with `new` is not guaranteed to be aligned to a
  cache line. This needs C++17, or a static/automatic queue.

### PreparePush / CommitPush
**Why:** with `Push()`, a message is written twice: first into your own variable,
then copied into the queue. `PreparePush()` gives you the slot inside the queue,
so the message is written once, directly where the consumer will read it.

```
Push         : fill a local variable -> copy into the slot -> consumer reads the slot
PreparePush  : fill the slot                               -> consumer reads the slot
```

They are two functions because the consumer must not see a half-written message:
`PreparePush()` reserves the slot, `CommitPush()` publishes it once it is complete.

**When to use which:** prefer `PreparePush` + `CommitPush` where possible. `Push()` is
kept for compatibility, and is still fine when the message already exists.

| situation | use |
|---|---|
| The message is built right before sending (parsing, `recv()`, `snprintf()`...) | `PreparePush` + `CommitPush` |
| The message is large, or contains a buffer such as `std::string` that is refilled every time | `PreparePush` + `CommitPush` |
| The message already exists and you still need it | `Push(message)` |
| The message already exists and you no longer need it, or it is move-only | `Push(std::move(message))` |
| The message is small (a few words) | `Push(message)`, the difference is negligible |

**Rules:**
- Call `CommitPush()` once, and only after `PreparePush()` returned `QUEUE_OK`.
- The slot still contains an old message: set every field.
- Do not touch the slot after `CommitPush()`: it belongs to the consumer.
- Without `CommitPush()` nothing is sent, and the next `PreparePush()` returns the
  same slot. So it is safe to give up halfway, for example when `recv()` fails.

### A slot is reused
The queue does not create a new space for each message. It creates its slots once
and goes around them, so the slot returned by `PreparePush()` is not empty: it may
still contain an old message. For example, a queue of capacity 2 has 3 slots (one
is always left unused, to tell "full" from "empty"):

```
1st message -> slot 0
2nd message -> slot 1
3rd message -> slot 2
4th message -> slot 0   <- still contains the 1st message
```

`CommitPop()` only marks the slot as free, it does not clear it. If you set only
some of the fields, the old values of the others are sent:

```cpp
// the 1st message was : id = 1, text = "hello"

slot->id = 4;          // the same slot again, but text is not set
queue.CommitPush();    // the consumer gets id = 4, text = "hello" (wrong)
```

So set every field, and clear the ones you have no value for (`slot->text.clear()`).

**Containers: call `clear()` before appending.** Assigning replaces the old content,
but appending adds to it. For example, with `items` added to `Message`:

```cpp
struct Message {
    int              id;
    std::string      text;
    std::vector<int> items;    // added
};
```

If the slot still contains `items = {10, 20}` from an old message:

```cpp
// wrong
slot->items.push_back(30);     // {10, 20, 30} : added after the old data

// right
slot->items.clear();           // {}
slot->items.push_back(30);     // {30}
```

| operation | old content | `clear()` first |
|---|---|---|
| `items = other`, `items.assign(...)`, `text = "abc"` | replaced | not needed |
| `items.push_back(x)`, `items.insert(...)`, `text += "abc"`, `text.append(...)` | **kept** | **needed** |

`clear()` on a `std::vector` keeps its memory, so the slot is still reused without
a new allocation.

**`Push()` does not have this problem.** It assigns your whole message to the slot
(`slot = message`), so every field is replaced:

```cpp
Message message;                 // your own variable: items is empty
message.id = 4;
message.items.push_back(30);     // {30}
queue.Push(message);             // {10, 20} in the slot is replaced by {30}
```

But if you keep using the same `message` variable in a loop, it is your variable
that accumulates old data, so `message.items.clear()` is needed there too.

Slots are reused for speed: a `std::string` keeps the memory it already has, so
nothing is allocated as long as the new text fits in it.

## build
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

| option | default | |
|---|---|---|
| `NBSPSC_BUILD_SAMPLE` | ON | `nbspsc_sample` |
| `NBSPSC_BUILD_TESTS` | ON | `nbspsc_tests`, downloads GoogleTest 1.12.1 |
| `NBSPSC_BUILD_BENCHMARK` | ON | `nbspsc_benchmark` |

## test
```
ctest --test-dir build -C Release --output-on-failure
```
(`--test-dir` needs CMake 3.20; otherwise run `ctest` inside `build`.)

With ThreadSanitizer (gcc, clang):
```
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_CXX_FLAGS=-fsanitize=thread
```
If it stops with "unexpected memory mapping", run the build and `ctest` under
`setarch -R`.

## benchmark
```
nbspsc_benchmark [messages] [repeats] [producer cpu] [consumer cpu]
```

| argument | default | |
|---|---|---|
| `messages` | 2000000 | messages sent per measurement (1/5 of it for 2048 bytes, 1/10 for round trips) |
| `repeats` | 7 | how many times each measurement is repeated; the median, min and max are printed |
| `producer cpu` | 0 | cpu number the producer thread is pinned to, `-1` : not pinned |
| `consumer cpu` | 1 | cpu number the consumer thread is pinned to, `-1` : not pinned |

```
nbspsc_benchmark                    # defaults
nbspsc_benchmark 5000000 11         # more messages and repeats
nbspsc_benchmark 2000000 7 2 4      # producer on cpu 2, consumer on cpu 4
nbspsc_benchmark 2000000 7 -1 -1    # let the OS schedule the threads
```
Pinning works on Linux and Windows only. Use two different cpus.
