#pragma once

// The GPU-free half of the render-thread handoff: frame snapshots and the sequenced texture-op
// queue (decisions "Snapshots and threads").
//
// The UI thread calls capture, the texture calls, bindExternal and take; the render thread (any
// one thread at a time) calls drainOps and markPrepared and drops frames; framesAllocated and
// queuedBytes may be called from either.
//
// Ops move through three kinds of queue, each an op vector plus a pixel arena: the UI thread's
// staged queue (pixels are copied, premultiplied, collapsed and compacted there, without a lock),
// the published batches (one per take that had ops), and the render thread's draining queue.
// One mutex (in the shared FramePool) guards the frame pool, the published batches and the spare
// queues, and is held only to move or swap queues or to mark published ops dead: O(ops), never
// O(bytes). Emptied queues go back to the UI thread as spares, so steady state reuses capacity.
// While prepare is skipped, superseded bytes in published batches are reclaimed by copying the
// live ops into one new batch outside the lock and swapping it in (compactPublished), so the
// arenas stay within a small factor of the live queued bytes plus one batch.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan::detail {

// One queued texture call. `sequence` numbers every op from 1 in call order. `desc` is the
// texture's (Create, Update). `pixels` is valid only during drainOps' visit; RGBA8 pixels are
// premultiplied (wb::detail::premultiplyRgba8). `view` and `layout` belong to Bind.
struct TextureOp {
  enum Kind : std::uint8_t { Create, Update, Destroy, Bind } kind = Create;
  TextureId id = TextureId::Invalid;
  TextureDesc desc{0, 0, PixelFormat::RGBA8};
  int x = 0, y = 0, w = 0, h = 0;
  std::span<const std::byte> pixels{};
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  std::uint64_t sequence = 0;
};

// One window of a frame: a copy of its FrameOutput, the draw list included.
struct WindowSnapshot {
  WindowId window{};
  Size pixelSize{};
  float scale = 1.0f;
  DrawList list;
  std::uint64_t contentHash = 0;  // a world screen's: it changes when the screen must be drawn again
};

// The pooled storage behind a Frame.
struct FrameData {
  std::uint64_t number = 0;
  std::uint64_t opSequence = 0;
  std::uint64_t generation = 0;  // FrameExchange::generation() when it was taken
  std::vector<WindowId> windows;
  // The first windows.size() entries are this frame's; the rest only keep their capacity.
  std::vector<WindowSnapshot> snapshots;

  std::span<const WindowSnapshot> captured() const { return {snapshots.data(), windows.size()}; }
};

// Frames not handed out, shared by the exchange and every Frame. `mutex` also guards the
// exchange's pending op queue (one mutex for both).
struct FramePool {
  explicit FramePool(std::size_t keepFrames);

  // A free frame, or a new one (counted in `allocated`).
  std::unique_ptr<FrameData> acquire();
  // Keeps the frame while fewer than `keep` are free; frees it otherwise.
  void release(std::unique_ptr<FrameData> frame);

  std::mutex mutex;
  const std::size_t keep;
  std::vector<std::unique_ptr<FrameData>> free;  // guarded by mutex
  std::uint64_t allocated = 0;                    // guarded by mutex
};

// The renderer's view of a Frame's internals.
struct FrameAccess {
  static Frame make(std::shared_ptr<FramePool> pool, std::unique_ptr<FrameData> data);
  // Null for an empty frame.
  static const FrameData* data(const Frame& frame) { return frame.data_; }
  // The pool of the exchange that made the frame (null for an empty frame), so a renderer can
  // refuse a frame another exchange made.
  static const FramePool* pool(const Frame& frame) { return frame.pool_.get(); }
};

class FrameExchange {
 public:
  // The pool keeps up to framesInFlight + 2 frames (framesInFlight is at least 1).
  explicit FrameExchange(std::uint32_t framesInFlight);
  ~FrameExchange();
  FrameExchange(const FrameExchange&) = delete;
  FrameExchange& operator=(const FrameExchange&) = delete;

  // UI thread. Copies each output's draw list into the open frame (opening one from the pool if
  // needed), replacing what an earlier capture since the last take put there.
  void capture(std::span<const FrameOutput> outputs);
  // UI thread. Queue texture ops. Create needs a valid id and size and exactly
  // width * height * bytesPerPixel pixel bytes, and replaces the texture; Update needs a created
  // texture and a non-empty region inside it with exactly matching pixel bytes. Calls that fail
  // these checks queue nothing. An Update covering the whole texture supersedes the earlier
  // Updates of that id not yet handed to the render thread: staged ones are dropped at once,
  // published ones are marked dead when this one is published, and neither is visited or counted
  // in queuedBytes any more. Such an Update may be one an already taken frame's opSequence covers:
  // that frame, prepared later, shows the texture without it, and the superseding Update arrives
  // with the first frame whose opSequence covers it (as the SDL UploadQueue behaves).
  void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels);
  void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels);
  void destroyTexture(TextureId id);
  // UI thread. Binds a host image view under `id` (a null view unbinds). The id takes no updates
  // until it is created again.
  void bindExternal(TextureId id, VkImageView view, VkImageLayout layout);
  // UI thread. Closes the open frame (number = previous + 1, opSequence = the last queued op's),
  // publishes the staged ops to the render thread, and returns the frame; or returns an empty
  // Frame when capture was not called since the last take (the ops then stay staged).
  Frame take();
  // UI thread, test hook: called after each chunk (at most 1 MiB) of an op's pixels is copied and
  // premultiplied into the staged queue, with the bytes of that op copied so far, and after each
  // op a compaction of the published batches copies, with the bytes copied so far.
  void setCopyHook(std::function<void(std::size_t copied)> hook) { copyHook_ = std::move(hook); }
  // Any thread, test hook: whether the exchange's mutex was free (it is taken and released at once).
  bool mutexFreeForTest() const;
  // Test hook, while the render thread is idle: arena bytes (capacity) every op queue holds.
  std::size_t retainedBytesForTest() const;

  // Render thread. Calls visit(const TextureOp&) for every queued op with a sequence up to
  // `upToOpSequence` not visited yet, in sequence order. Only ops published by a take are seen;
  // a taken frame's ops always are. Superseded (dead) ops are skipped.
  template <class F>
  void drainOps(std::uint64_t upToOpSequence, F&& visit) {
    while (const TextureOp* op = nextOp(upToOpSequence)) {
      visit(*op);
      opVisited();
    }
  }
  // Either thread. Whether `frame` came from this exchange's take (false for an empty frame).
  bool owns(const Frame& frame) const { return frame.empty() ? false : FrameAccess::pool(frame) == pool_.get(); }
  // Render thread. True when `frameNumber` is not older than the last one marked (marking the
  // same number again is true); false for an older number.
  bool markPrepared(std::uint64_t frameNumber);

  // The renderer's recreate, while neither thread calls the exchange: drops every queued op
  // (staged, published and draining), the open frame and the textures the UI side knows, and
  // starts a new generation, so frames taken before are no longer this generation's.
  void reset();
  // Either thread. Starts at 0; reset adds 1.
  std::uint64_t generation() const { return generation_.load(std::memory_order_relaxed); }

  // Either thread. Frames allocated so far (growth past the pool).
  std::uint64_t framesAllocated() const;
  // Either thread. Pixel bytes of the queued, not yet visited ops.
  std::uint64_t queuedBytes() const;

 private:
  struct QueuedOp {
    TextureOp op;  // pixels empty while queued
    std::size_t pixelOffset = 0;
    std::size_t pixelBytes = 0;
    bool fullUpdate = false;  // an Update covering the whole texture
    bool dead = false;        // superseded after publishing: skipped, its bytes no longer counted
  };
  struct OpQueue {
    std::vector<QueuedOp> ops;
    std::vector<std::byte> arena;
    std::size_t liveBytes = 0;  // arena bytes the live ops reference
    std::size_t deadOps = 0;
    void clear();
    // Drops unreferenced arena bytes when they outnumber the live ones (ops keep their order).
    // Staged queues only: published ops are never dropped, only marked dead.
    void compact();
  };

  // UI thread: assigns the next sequence and appends to the staged queue, without the lock.
  void enqueue(TextureOp op, std::span<const std::byte> pixels);
  void appendPixels(std::span<const std::byte> pixels, bool premultiply);
  // UI thread: hands the staged queue to the render thread (take).
  void publish();
  // UI thread: replaces the published batches with one holding only their live ops, when the
  // render thread took none of them since `refillsSeen` (otherwise the copy is dropped).
  void compactPublished(std::uint64_t refillsSeen);
  // Render thread.
  const TextureOp* nextOp(std::uint64_t upToOpSequence);
  bool refill();
  void opVisited();

  std::shared_ptr<FramePool> pool_;

  // UI thread only.
  std::unordered_map<TextureId, TextureDesc> textures_;
  std::unique_ptr<FrameData> open_;
  std::uint64_t lastNumber_ = 0;
  std::uint64_t lastSequence_ = 0;
  OpQueue staged_;
  std::function<void(std::size_t)> copyHook_;
  // Published batches as publish saw them, for compactPublished.
  struct BatchView {
    const QueuedOp* ops;
    std::size_t count;
    const std::byte* arena;
  };
  std::vector<BatchView> compactViews_;
  OpQueue compacted_;
  std::vector<OpQueue> discard_;  // queues taken out under the lock, freed after it

  // Guarded by pool_->mutex: published batches, oldest first, and emptied queues for the UI
  // thread to reuse (a spare may still hold stale ops; only the UI thread clears one, when it
  // takes it).
  std::vector<OpQueue> published_;
  std::vector<OpQueue> spares_;
  std::uint64_t refills_ = 0;  // batches the render thread has taken

  // Render thread only.
  OpQueue draining_;
  std::size_t cursor_ = 0;
  TextureOp current_{};
  std::uint64_t lastPrepared_ = 0;

  std::atomic<std::uint64_t> queuedBytes_{0};
  std::atomic<std::uint64_t> generation_{0};
};

// A per-slot ring of byte offsets (staging, vertex, index or uniform buffer). allocate returns
// UINT64_MAX past capacity and records the power-of-two size the ring needs; reset starts the
// ring over at that size. The owner must read overflowNeeded() (or compare capacity() before and
// after) and replace its buffer before handing out offsets again: reset clears the signal.
class SlotRing {
 public:
  explicit SlotRing(std::uint64_t capacity) : capacity_(capacity) {}

  // The offset of `bytes` aligned to `alignment` (0 counts as 1), or UINT64_MAX when they do not
  // fit; the overflowing call's bytes still count towards overflowNeeded.
  std::uint64_t allocate(std::uint64_t bytes, std::uint64_t alignment);
  // Starts over, at overflowNeeded() bytes when the ring overflowed since the last reset.
  void reset();
  std::uint64_t capacity() const { return capacity_; }
  // Bytes handed out since the last reset.
  std::uint64_t used() const { return used_; }
  // The power-of-two capacity the next reset grows to, or 0 when nothing overflowed.
  std::uint64_t overflowNeeded() const { return overflowNeeded_; }

 private:
  std::uint64_t capacity_;
  std::uint64_t used_ = 0;    // bytes handed out
  std::uint64_t demand_ = 0;  // bytes asked for, overflowing calls included
  std::uint64_t overflowNeeded_ = 0;
};

}  // namespace wb::vulkan::detail
