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
    : pool_(std::make_shared<FramePool>(static_cast<std::size_t>(std::max<std::uint32_t>(framesInFlight, 1)) + 2)) {}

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
    if (out.drawList) {
      // assign keeps the capacity a pooled frame already has.
      snap.list.vertices.assign(out.drawList->vertices.begin(), out.drawList->vertices.end());
      snap.list.indices.assign(out.drawList->indices.begin(), out.drawList->indices.end());
      snap.list.commands.assign(out.drawList->commands.begin(), out.drawList->commands.end());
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
  const std::scoped_lock lock(pool_->mutex);
  if (fullUpdate) {
    // The earlier Updates of this id still on the UI side are superseded.
    std::size_t dropped = 0;
    std::erase_if(pending_.ops, [&](const QueuedOp& q) {
      if (q.op.kind != TextureOp::Update || q.op.id != op.id) return false;
      dropped += q.pixelBytes;
      return true;
    });
    if (dropped > 0) {
      pending_.liveBytes -= dropped;
      queuedBytes_.fetch_sub(dropped, std::memory_order_relaxed);
      pending_.compact();
    }
  }
  QueuedOp q{op, pending_.arena.size(), pixels.size()};
  if (!pixels.empty()) {
    pending_.arena.insert(pending_.arena.end(), pixels.begin(), pixels.end());
    if (op.desc.format == PixelFormat::RGBA8)
      wb::detail::premultiplyRgba8(std::span(pending_.arena).subspan(q.pixelOffset, q.pixelBytes));
    pending_.liveBytes += pixels.size();
    queuedBytes_.fetch_add(pixels.size(), std::memory_order_relaxed);
  }
  pending_.ops.push_back(q);
}

Frame FrameExchange::take() {
  if (!open_) return Frame{};
  open_->number = ++lastNumber_;
  open_->opSequence = lastSequence_;
  return FrameAccess::make(pool_, std::move(open_));
}

const TextureOp* FrameExchange::nextOp(std::uint64_t upToOpSequence) {
  if (cursor_ == draining_.ops.size()) {
    draining_.clear();
    cursor_ = 0;
    {
      const std::scoped_lock lock(pool_->mutex);
      std::swap(pending_, draining_);
    }
    if (draining_.ops.empty()) return nullptr;
  }
  const QueuedOp& q = draining_.ops[cursor_];
  if (q.op.sequence > upToOpSequence) return nullptr;
  current_ = q.op;
  current_.pixels = std::span<const std::byte>(draining_.arena).subspan(q.pixelOffset, q.pixelBytes);
  return &current_;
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
  const std::uint64_t align = alignment == 0 ? 1 : alignment;
  const auto alignUp = [align](std::uint64_t v) { return (v + align - 1) / align * align; };
  demand_ = alignUp(demand_) + bytes;
  const std::uint64_t offset = alignUp(used_);
  if (offset > capacity_ || bytes > capacity_ - offset) {
    overflowNeeded_ = std::max(overflowNeeded_, std::bit_ceil(std::max(demand_, capacity_ + 1)));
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
