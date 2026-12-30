#include "frame_exchange.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>

#include "widgetbox/detail/render_plan.hpp"

namespace wb::vulkan {

Frame::Frame() noexcept = default;

Frame::Frame(Frame&& other) noexcept
    : pool_(std::move(other.pool_)), data_(std::exchange(other.data_, nullptr)) {}

Frame& Frame::operator=(Frame&& other) noexcept {
  if (this != &other) {
    Frame old(std::move(*this));
    pool_ = std::move(other.pool_);
    data_ = std::exchange(other.data_, nullptr);
  }
  return *this;
}

Frame::~Frame() {
  if (data_) pool_->release(std::unique_ptr<detail::FrameData>(data_));
}

bool Frame::empty() const { return data_ == nullptr; }
std::uint64_t Frame::number() const { return data_ ? data_->number : 0; }
std::uint64_t Frame::opSequence() const { return data_ ? data_->opSequence : 0; }
std::span<const WindowId> Frame::windows() const {
  return data_ ? std::span<const WindowId>(data_->windows) : std::span<const WindowId>();
}

}  // namespace wb::vulkan

namespace wb::vulkan::detail {

namespace {

constexpr std::size_t kReservedQueues = 8;
// Pixels are copied (and premultiplied) in chunks of this many bytes, a multiple of 4.
constexpr std::size_t kCopyChunk = std::size_t{1} << 20;

std::size_t pixelBytes(const TextureDesc& desc, int w, int h) {
  return static_cast<std::size_t>(w) * static_cast<std::size_t>(h) *
         static_cast<std::size_t>(bytesPerPixel(desc.format));
}

}  // namespace

FramePool::FramePool(std::size_t keepFrames) : keep(keepFrames) { free.reserve(keep); }

std::unique_ptr<FrameData> FramePool::acquire() {
  {
    const std::scoped_lock lock(mutex);
    if (!free.empty()) {
      auto frame = std::move(free.back());
      free.pop_back();
      return frame;
    }
    ++allocated;
  }
  return std::make_unique<FrameData>();
}

void FramePool::release(std::unique_ptr<FrameData> frame) {
  {
    const std::scoped_lock lock(mutex);
    if (free.size() < keep) {
      free.push_back(std::move(frame));
      return;
    }
  }
  // Past the pool: freed here, outside the lock.
}

Frame FrameAccess::make(std::shared_ptr<FramePool> pool, std::unique_ptr<FrameData> data) {
  Frame frame;
  frame.pool_ = std::move(pool);
  frame.data_ = data.release();
  return frame;
}

void FrameExchange::OpQueue::clear() {
  ops.clear();
  arena.clear();
  liveBytes = 0;
  deadOps = 0;
}

void FrameExchange::OpQueue::compact() {
  if (arena.size() - liveBytes <= liveBytes) return;
  // Ops reference the arena in increasing offset order, so moving each run down in order never
  // overwrites a later one.
  std::size_t end = 0;
  for (QueuedOp& q : ops) {
    if (q.pixelBytes == 0) continue;
    if (q.pixelOffset != end) std::memmove(arena.data() + end, arena.data() + q.pixelOffset, q.pixelBytes);
    q.pixelOffset = end;
    end += q.pixelBytes;
  }
  arena.resize(end);
}

FrameExchange::FrameExchange(std::uint32_t framesInFlight)
    : pool_(std::make_shared<FramePool>(static_cast<std::size_t>(std::max<std::uint32_t>(framesInFlight, 1)) + 2)) {
  // Steady state circulates three queues (staged, one published, draining); more published
  // batches only build up while prepare is skipped, which may grow these.
  published_.reserve(kReservedQueues);
  spares_.reserve(kReservedQueues + 2);
  compactViews_.reserve(kReservedQueues);
  discard_.reserve(kReservedQueues);
}

FrameExchange::~FrameExchange() = default;

void FrameExchange::capture(std::span<const FrameOutput> outputs) {
  if (!open_) open_ = pool_->acquire();
  FrameData& frame = *open_;
  frame.windows.clear();
  if (frame.snapshots.size() < outputs.size()) frame.snapshots.resize(outputs.size());
  for (std::size_t i = 0; i < outputs.size(); ++i) {
    const FrameOutput& out = outputs[i];
    WindowSnapshot& snap = frame.snapshots[i];
    snap.window = out.window;
    snap.pixelSize = out.pixelSize;
    snap.scale = out.scale;
    snap.contentHash = out.contentHash;
    if (out.drawList) {
      // assign keeps the capacity a pooled frame already has.
      snap.list.vertices.assign(out.drawList->vertices.begin(), out.drawList->vertices.end());
      snap.list.indices.assign(out.drawList->indices.begin(), out.drawList->indices.end());
      snap.list.commands.assign(out.drawList->commands.begin(), out.drawList->commands.end());
      snap.list.layers.assign(out.drawList->layers.begin(), out.drawList->layers.end());  // 3c effects
    } else {
      snap.list.clear();
    }
    frame.windows.push_back(out.window);
  }
}

void FrameExchange::createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) {
  if (id == TextureId::Invalid || desc.width <= 0 || desc.height <= 0 ||
      pixels.size() != pixelBytes(desc, desc.width, desc.height))
    return;
  textures_.insert_or_assign(id, desc);
  TextureOp op;
  op.kind = TextureOp::Create;
  op.id = id;
  op.desc = desc;
  op.w = desc.width;
  op.h = desc.height;
  enqueue(op, pixels);
}

void FrameExchange::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  const auto it = textures_.find(id);
  if (it == textures_.end()) return;
  const TextureDesc& desc = it->second;
  if (w <= 0 || h <= 0 || x < 0 || y < 0) return;
  if (static_cast<long long>(x) + w > desc.width || static_cast<long long>(y) + h > desc.height) return;
  if (pixels.size() != pixelBytes(desc, w, h)) return;
  TextureOp op;
  op.kind = TextureOp::Update;
  op.id = id;
  op.desc = desc;
  op.x = x;
  op.y = y;
  op.w = w;
  op.h = h;
  enqueue(op, pixels);
}

void FrameExchange::destroyTexture(TextureId id) {
  if (id == TextureId::Invalid) return;
  textures_.erase(id);
  TextureOp op;
  op.kind = TextureOp::Destroy;
  op.id = id;
  enqueue(op, {});
}

void FrameExchange::bindExternal(TextureId id, VkImageView view, VkImageLayout layout) {
  if (id == TextureId::Invalid) return;
  textures_.erase(id);
  TextureOp op;
  op.kind = TextureOp::Bind;
  op.id = id;
  op.view = view;
  op.layout = layout;
  enqueue(op, {});
}

void FrameExchange::enqueue(TextureOp op, std::span<const std::byte> pixels) {
  op.sequence = ++lastSequence_;
  const bool fullUpdate = op.kind == TextureOp::Update && op.x == 0 && op.y == 0 &&
                          op.w == op.desc.width && op.h == op.desc.height;
  if (fullUpdate) {
    // The earlier staged Updates of this id are superseded (published ones are marked at publish).
    std::size_t dropped = 0;
    std::erase_if(staged_.ops, [&](const QueuedOp& e) {
      if (e.op.kind != TextureOp::Update || e.op.id != op.id) return false;
      dropped += e.pixelBytes;
      return true;
    });
    if (dropped > 0) {
      staged_.liveBytes -= dropped;
      queuedBytes_.fetch_sub(dropped, std::memory_order_relaxed);
      staged_.compact();
    }
  }
  QueuedOp q{op, staged_.arena.size(), pixels.size()};
  q.fullUpdate = fullUpdate;
  if (!pixels.empty()) appendPixels(pixels, op.desc.format == PixelFormat::RGBA8);
  staged_.ops.push_back(q);
}

void FrameExchange::appendPixels(std::span<const std::byte> pixels, bool premultiply) {
  std::vector<std::byte>& arena = staged_.arena;
  const std::size_t needed = arena.size() + pixels.size();
  if (arena.capacity() < needed) arena.reserve(std::max(needed, arena.capacity() * 2));
  for (std::size_t done = 0; done < pixels.size();) {
    const std::size_t n = std::min(kCopyChunk, pixels.size() - done);
    const std::size_t at = arena.size();
    arena.insert(arena.end(), pixels.begin() + static_cast<std::ptrdiff_t>(done),
                 pixels.begin() + static_cast<std::ptrdiff_t>(done + n));
    if (premultiply) wb::detail::premultiplyRgba8(std::span(arena).subspan(at, n));
    done += n;
    if (copyHook_) copyHook_(done);
  }
  staged_.liveBytes += pixels.size();
  queuedBytes_.fetch_add(pixels.size(), std::memory_order_relaxed);
}

void FrameExchange::publish() {
  if (staged_.ops.empty()) return;
  std::size_t dropped = 0;
  bool compact = false;
  std::uint64_t refillsSeen = 0;
  {
    const std::scoped_lock lock(pool_->mutex);
    // Published Updates superseded by a staged full update are marked dead, never removed or
    // compacted here: the lock only moves queues and flips flags.
    for (const QueuedOp& full : staged_.ops) {
      if (!full.fullUpdate) continue;
      for (OpQueue& batch : published_) {
        for (QueuedOp& e : batch.ops) {
          if (e.dead || e.op.kind != TextureOp::Update || e.op.id != full.op.id) continue;
          e.dead = true;
          ++batch.deadOps;
          batch.liveBytes -= e.pixelBytes;
          dropped += e.pixelBytes;
        }
      }
    }
    // A batch whose every op is dead goes back as a spare, so a texture fully updated every frame
    // while prepare is skipped holds one batch, not one per frame.
    std::size_t kept = 0;
    for (std::size_t r = 0; r < published_.size(); ++r) {
      if (published_[r].deadOps == published_[r].ops.size()) {
        spares_.push_back(std::move(published_[r]));
      } else {
        if (kept != r) published_[kept] = std::move(published_[r]);
        ++kept;
      }
    }
    published_.erase(published_.begin() + static_cast<std::ptrdiff_t>(kept), published_.end());
    published_.push_back(std::move(staged_));
    if (!spares_.empty()) {
      staged_ = std::move(spares_.back());
      spares_.pop_back();
    }
    // Spares past kReservedQueues are freed below, outside the lock.
    while (spares_.size() > kReservedQueues) {
      discard_.push_back(std::move(spares_.back()));
      spares_.pop_back();
    }
    // Batches that still hold live ops keep their dead bytes until drained. When those outnumber
    // the live ones (prepare skipped while full updates mix with other ops), the batches are
    // compacted below: copied outside the lock, then swapped in if the render thread took none.
    std::size_t arenaBytes = 0, liveBytes = 0;
    for (const OpQueue& batch : published_) {
      arenaBytes += batch.arena.size();
      liveBytes += batch.liveBytes;
    }
    if (published_.size() > 1 && arenaBytes - liveBytes > liveBytes) {
      compact = true;
      refillsSeen = refills_;
      compactViews_.clear();
      for (const OpQueue& batch : published_)
        compactViews_.push_back({batch.ops.data(), batch.ops.size(), batch.arena.data()});
    }
  }
  if (dropped > 0) queuedBytes_.fetch_sub(dropped, std::memory_order_relaxed);
  staged_.clear();  // a spare may hold stale ops; cleared here, outside the lock
  discard_.clear();
  if (compact) compactPublished(refillsSeen);
}

void FrameExchange::compactPublished(std::uint64_t refillsSeen) {
  // The viewed ops and bytes stay alive and unchanged while this runs: the render thread only
  // reads them and moves the vectors that own them (which keeps their storage and elements), it
  // never clears a queue, queues are cleared and freed only by this thread, and ops are marked
  // dead only by publish, on this thread.
  compacted_.clear();
  std::size_t bytes = 0;
  for (const BatchView& view : compactViews_)
    for (std::size_t k = 0; k < view.count; ++k)
      if (!view.ops[k].dead) bytes += view.ops[k].pixelBytes;
  compacted_.arena.reserve(bytes);
  for (const BatchView& view : compactViews_) {
    for (std::size_t k = 0; k < view.count; ++k) {
      const QueuedOp& e = view.ops[k];
      if (e.dead) continue;
      QueuedOp copy = e;
      copy.pixelOffset = compacted_.arena.size();
      compacted_.arena.insert(compacted_.arena.end(), view.arena + e.pixelOffset,
                              view.arena + e.pixelOffset + e.pixelBytes);
      compacted_.ops.push_back(copy);
      if (copyHook_) copyHook_(compacted_.arena.size());
    }
  }
  compacted_.liveBytes = bytes;
  {
    const std::scoped_lock lock(pool_->mutex);
    // Swapped in only when the render thread took no batch meanwhile (only this thread adds
    // batches), so every op is still in exactly one place, in order.
    if (refills_ == refillsSeen && published_.size() == compactViews_.size()) {
      for (OpQueue& batch : published_) discard_.push_back(std::move(batch));
      published_.clear();
      published_.push_back(std::move(compacted_));
    }
  }
  compactViews_.clear();
  compacted_.clear();
  discard_.clear();  // the replaced batches are freed outside the lock
}

std::size_t FrameExchange::retainedBytesForTest() const {
  std::size_t bytes = staged_.arena.capacity() + compacted_.arena.capacity() + draining_.arena.capacity();
  const std::scoped_lock lock(pool_->mutex);
  for (const OpQueue& batch : published_) bytes += batch.arena.capacity();
  for (const OpQueue& batch : spares_) bytes += batch.arena.capacity();
  return bytes;
}

Frame FrameExchange::take() {
  if (!open_) return Frame{};
  open_->number = ++lastNumber_;
  open_->opSequence = lastSequence_;
  open_->generation = generation();
  publish();
  return FrameAccess::make(pool_, std::move(open_));
}

void FrameExchange::reset() {
  if (open_) pool_->release(std::move(open_));
  textures_.clear();
  staged_.clear();
  draining_.clear();
  cursor_ = 0;
  {
    const std::scoped_lock lock(pool_->mutex);
    // Handed back as spares (cleared when the UI thread takes one).
    for (OpQueue& batch : published_) spares_.push_back(std::move(batch));
    published_.clear();
  }
  queuedBytes_.store(0, std::memory_order_relaxed);
  generation_.fetch_add(1, std::memory_order_relaxed);
}

bool FrameExchange::mutexFreeForTest() const {
  if (!pool_->mutex.try_lock()) return false;
  pool_->mutex.unlock();
  return true;
}

const TextureOp* FrameExchange::nextOp(std::uint64_t upToOpSequence) {
  for (;;) {
    if (cursor_ == draining_.ops.size()) {
      if (!refill()) return nullptr;
      continue;
    }
    const QueuedOp& q = draining_.ops[cursor_];
    if (q.op.sequence > upToOpSequence) return nullptr;
    if (q.dead) {
      ++cursor_;
      continue;
    }
    current_ = q.op;
    current_.pixels = std::span<const std::byte>(draining_.arena).subspan(q.pixelOffset, q.pixelBytes);
    return &current_;
  }
}

bool FrameExchange::refill() {
  const std::scoped_lock lock(pool_->mutex);
  if (published_.empty()) return false;
  ++refills_;
  // Handed back uncleared: a compaction on the UI thread may still be reading these ops and
  // bytes, so only the UI thread clears a spare (when it takes one).
  cursor_ = 0;
  spares_.push_back(std::move(draining_));
  draining_ = std::move(published_.front());
  published_.erase(published_.begin());
  return true;
}

void FrameExchange::opVisited() {
  queuedBytes_.fetch_sub(draining_.ops[cursor_].pixelBytes, std::memory_order_relaxed);
  ++cursor_;
}

bool FrameExchange::markPrepared(std::uint64_t frameNumber) {
  if (frameNumber < lastPrepared_) return false;
  lastPrepared_ = frameNumber;
  return true;
}

std::uint64_t FrameExchange::framesAllocated() const {
  const std::scoped_lock lock(pool_->mutex);
  return pool_->allocated;
}

std::uint64_t FrameExchange::queuedBytes() const { return queuedBytes_.load(std::memory_order_relaxed); }

std::uint64_t SlotRing::allocate(std::uint64_t bytes, std::uint64_t alignment) {
  // Demand saturates at 2^63, the largest power of two a uint64 holds.
  constexpr std::uint64_t kMaxDemand = std::uint64_t{1} << 63;
  const std::uint64_t align = alignment == 0 ? 1 : std::min(alignment, kMaxDemand);
  const auto alignUp = [align](std::uint64_t v) { return (v + align - 1) / align * align; };
  const std::uint64_t start = alignUp(demand_);  // demand_ <= 2^63, so this cannot wrap
  demand_ = start > kMaxDemand || bytes > kMaxDemand - start ? kMaxDemand : start + bytes;
  const std::uint64_t offset = alignUp(used_);
  if (offset > capacity_ || bytes > capacity_ - offset) {
    overflowNeeded_ = std::max(overflowNeeded_, std::bit_ceil(std::max(demand_, std::min(capacity_, kMaxDemand - 1) + 1)));
    return UINT64_MAX;
  }
  used_ = offset + bytes;
  return offset;
}

void SlotRing::reset() {
  if (overflowNeeded_ > capacity_) capacity_ = overflowNeeded_;
  overflowNeeded_ = 0;
  used_ = 0;
  demand_ = 0;
}

}  // namespace wb::vulkan::detail
