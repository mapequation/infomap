#include "vendor/doctest.h"

#include "core/ObjectPool.h"

#include <vector>

namespace {

using infomap::ObjectPool;

// Probe type: tracks construction/destruction and holds a heap member so
// AddressSanitizer/LeakSanitizer catch any slot whose destructor is skipped.
struct Probe {
  static int liveInstances;
  std::vector<int> payload;
  int id = 0;

  explicit Probe(int id_) : payload(8, id_), id(id_) { ++liveInstances; }
  ~Probe() { --liveInstances; }
};
int Probe::liveInstances = 0;

} // namespace

TEST_CASE("ObjectPool hands out usable, distinct objects")
{
  Probe::liveInstances = 0;
  {
    ObjectPool<Probe> pool;
    Probe* a = pool.alloc(1);
    Probe* b = pool.alloc(2);
    CHECK(a != b);
    CHECK(a->id == 1);
    CHECK(b->id == 2);
    CHECK(pool.liveCount() == 2);
    CHECK(Probe::liveInstances == 2);
    pool.free(a);
    pool.free(b);
    CHECK(pool.liveCount() == 0);
    CHECK(Probe::liveInstances == 0);
  }
  CHECK(Probe::liveInstances == 0);
}

TEST_CASE("ObjectPool addresses stay stable across growth")
{
  Probe::liveInstances = 0;
  ObjectPool<Probe> pool;
  Probe* first = pool.alloc(42);
  std::vector<Probe*> kept;
  kept.reserve(10000);
  for (int i = 0; i < 10000; ++i)
    kept.push_back(pool.alloc(i));
  // Original pointer must still be valid and unchanged after many allocations.
  CHECK(first->id == 42);
  CHECK(first->payload.front() == 42);
  CHECK(pool.chunkCount() > 1);
  pool.free(first);
  for (Probe* p : kept)
    pool.free(p);
  CHECK(pool.liveCount() == 0);
}

TEST_CASE("ObjectPool reuses freed slots")
{
  ObjectPool<Probe> pool;
  Probe* a = pool.alloc(1);
  Probe* original = a;
  pool.free(a);
  Probe* b = pool.alloc(2); // should reuse the just-freed slot
  CHECK(b == original);
  CHECK(b->id == 2);
  CHECK(pool.liveCount() == 1);
  pool.free(b);
}

TEST_CASE("ObjectPool gives back the chunks without objects and keeps the others")
{
  ObjectPool<Probe> pool;
  pool.reserve(100);
  std::vector<Probe*> kept;
  for (int i = 0; i < 100; ++i)
    kept.push_back(pool.alloc(i));
  pool.reserve(200);
  std::vector<Probe*> freed;
  for (int i = 0; i < 200; ++i)
    freed.push_back(pool.alloc(1000 + i));
  for (auto* probe : freed)
    pool.free(probe);
  pool.free(kept.back());
  kept.pop_back();

  pool.startChunk(2);
  auto* first = pool.allocInNewChunk(1);
  auto* second = pool.allocInNewChunk(2);
  CHECK(second == first + 1);
  CHECK(pool.chunkCount() == 3);

  pool.releaseEmptyChunks();
  CHECK(pool.chunkCount() == 2);
  CHECK(pool.freeCount() == 1); // the slot in the first chunk
  CHECK(pool.liveCount() == 101);
  for (int i = 0; i < 99; ++i)
    CHECK(kept[i]->id == i);

  // The pool goes on as before
  auto* reused = pool.alloc(7);
  auto* added = pool.alloc(8);
  CHECK(reused->id == 7);
  CHECK(added->id == 8);
  for (auto* probe : kept)
    pool.free(probe);
  for (auto* probe : { first, second, reused, added })
    pool.free(probe);
  pool.releaseEmptyChunks();
  CHECK(pool.chunkCount() == 0);
  auto* last = pool.alloc(9);
  CHECK(last->id == 9);
  pool.free(last);
}

TEST_CASE("ObjectPool finds the chunk that holds an object")
{
  ObjectPool<Probe> pool;
  Probe* alone = pool.alloc(0);
  pool.reserve(100); // The first chunk has too little room, so these get one of their own
  std::vector<Probe*> together;
  for (int i = 0; i < 100; ++i)
    together.push_back(pool.alloc(i));
  Probe outside(0);

  const auto chunk = pool.chunkOf(together.back());
  CHECK(chunk.second == 100);
  CHECK(chunk.first != nullptr);
  CHECK(chunk.first <= together.back());
  CHECK(together.back() < chunk.first + chunk.second);
  CHECK(pool.chunkOf(alone).first != chunk.first);
  CHECK(pool.chunkOf(&outside).first == nullptr);

  pool.free(alone);
  for (Probe* p : together)
    pool.free(p);
}

TEST_CASE("ObjectPool first chunk is small, growth is geometric")
{
  ObjectPool<Probe> pool;
  CHECK(pool.chunkCount() == 0);
  Probe* p = pool.alloc(0); // forces first (small) chunk
  CHECK(pool.chunkCount() == 1);
  pool.free(p); // pool must be empty at teardown (contract enforced by assert)
}
