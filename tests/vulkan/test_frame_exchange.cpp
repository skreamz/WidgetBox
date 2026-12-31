#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include "frame_exchange.hpp"

using wb::DrawCmd;
using wb::DrawList;
using wb::FrameOutput;
using wb::PixelFormat;
using wb::TextureDesc;
using wb::TextureId;
using wb::Vertex;
using wb::WindowId;
using wb::vulkan::Frame;
using wb::vulkan::detail::FrameAccess;
using wb::vulkan::detail::FrameData;
using wb::vulkan::detail::FrameExchange;
using wb::vulkan::detail::SlotRing;
using wb::vulkan::detail::TextureOp;

namespace {

DrawList makeList(float tag) {
  DrawList list;
  list.vertices = {Vertex{{tag, 1}, {0.25f, 0.5f}, 0xff00ff00u}, Vertex{{tag, 2}, {1, 0}, 0x80402010u},
                   Vertex{{tag, 3}, {0, 1}, 0xffffffffu}};
  list.indices = {0, 1, 2, 2, 1, 0};
  DrawCmd cmd;
  cmd.texture = TextureId{9};
  cmd.effect = wb::Effect::Textured;
  cmd.clip = {1, 2, 30, 40};
  cmd.indexOffset = 0;
  cmd.indexCount = 6;
  list.commands = {cmd, DrawCmd{TextureId::Invalid, wb::Effect::Solid, {0, 0, 5, 5}, 3, 3, {}, {}}};
  return list;
}

FrameOutput outputFor(WindowId window, const DrawList& list) { return {window, {64, 48}, 1.5f, &list}; }

bool sameVertices(std::span<const Vertex> a, std::span<const Vertex> b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].pos.x != b[i].pos.x || a[i].pos.y != b[i].pos.y || a[i].uv.x != b[i].uv.x ||
        a[i].uv.y != b[i].uv.y || a[i].color != b[i].color)
      return false;
  return true;
}

bool sameCommands(std::span<const DrawCmd> a, std::span<const DrawCmd> b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].texture != b[i].texture || a[i].effect != b[i].effect || a[i].clip.x != b[i].clip.x ||
        a[i].clip.y != b[i].clip.y || a[i].clip.w != b[i].clip.w || a[i].clip.h != b[i].clip.h ||
        a[i].indexOffset != b[i].indexOffset || a[i].indexCount != b[i].indexCount)
      return false;
  return true;
}

std::vector<std::byte> opaquePixels(int w, int h, std::uint8_t seed) {
  std::vector<std::byte> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < px.size(); ++i)
    px[i] = static_cast<std::byte>(i % 4 == 3 ? 255u : (seed + i) & 0xffu);
  return px;
}

// Captures one window with an empty draw list and takes the frame.
Frame captureAndTake(FrameExchange& ex) {
  const DrawList list;
  const FrameOutput out = outputFor(WindowId{1}, list);
  ex.capture(std::span(&out, 1));
  return ex.take();
}

std::vector<TextureOp::Kind> drainKinds(FrameExchange& ex, std::uint64_t upTo) {
  std::vector<TextureOp::Kind> kinds;
  ex.drainOps(upTo, [&](const TextureOp& op) { kinds.push_back(op.kind); });
  return kinds;
}

const TextureDesc kDesc{4, 4, PixelFormat::RGBA8};

}  // namespace

TEST_CASE("a frame holds copies of every window's draw list") {
  FrameExchange ex(2);
  DrawList a = makeList(10);
  DrawList b = makeList(20);
  const DrawList originalA = a;
  const DrawList originalB = b;
  const std::array outputs{outputFor(WindowId{3}, a), outputFor(WindowId{7}, b)};
  ex.capture(outputs);
  a.clear();
  b.clear();

  const Frame frame = ex.take();
  REQUIRE_FALSE(frame.empty());
  REQUIRE(frame.windows().size() == 2);
  CHECK(frame.windows()[0] == WindowId{3});
  CHECK(frame.windows()[1] == WindowId{7});
  const auto captured = FrameAccess::data(frame)->captured();
  REQUIRE(captured.size() == 2);
  for (std::size_t i = 0; i < 2; ++i) {
    const DrawList& original = i == 0 ? originalA : originalB;
    CHECK(captured[i].pixelSize == wb::Size{64, 48});
    CHECK(captured[i].scale == 1.5f);
    CHECK(sameVertices(captured[i].list.vertices, original.vertices));
    CHECK(captured[i].list.indices == original.indices);
    CHECK(sameCommands(captured[i].list.commands, original.commands));
  }
}

TEST_CASE("a frame holds the content hash of every window's last capture") {
  FrameExchange ex(2);
  const DrawList list = makeList(10);
  std::array outputs{outputFor(WindowId{3}, list), outputFor(WindowId{7}, list)};
  outputs[0].contentHash = 41;
  outputs[1].contentHash = 42;
  ex.capture(outputs);
  outputs[1].contentHash = 43;
  ex.capture(outputs);
  Frame frame = ex.take();
  const FrameData* data = FrameAccess::data(frame);
  CHECK(data->captured()[0].contentHash == 41);
  CHECK(data->captured()[1].contentHash == 43);
  // A window without one does not get what the pooled frame had.
  frame = {};
  outputs[0].contentHash = 0;
  ex.capture(outputs);
  frame = ex.take();
  CHECK(FrameAccess::data(frame) == data);
  CHECK(FrameAccess::data(frame)->captured()[0].contentHash == 0);
}

TEST_CASE("takeFrame without a render returns an empty frame and keeps texture ops queued") {
  FrameExchange ex(2);
  ex.createTexture(TextureId{5}, kDesc, opaquePixels(4, 4, 1));
  const Frame none = ex.take();
  CHECK(none.empty());
  CHECK(none.windows().empty());

  const Frame next = captureAndTake(ex);
  REQUIRE_FALSE(next.empty());
  CHECK(FrameAccess::pool(none) == nullptr);
  FrameExchange other(2);
  CHECK(FrameAccess::pool(next) != FrameAccess::pool(captureAndTake(other)));
  CHECK(drainKinds(ex, next.opSequence()) == std::vector{TextureOp::Create});
}

TEST_CASE("texture ops apply up to the frame's op sequence, in call order") {
  FrameExchange ex(2);
  const TextureId a{5};
  ex.createTexture(a, kDesc, opaquePixels(4, 4, 1));
  ex.updateTexture(a, 1, 1, 2, 2, opaquePixels(2, 2, 2));
  const Frame f1 = captureAndTake(ex);
  ex.destroyTexture(a);
  const Frame f2 = captureAndTake(ex);
  CHECK(f2.opSequence() > f1.opSequence());

  std::vector<TextureOp> seen;
  ex.drainOps(f1.opSequence(), [&](const TextureOp& op) { seen.push_back(op); });
  REQUIRE(seen.size() == 2);
  CHECK(seen[0].kind == TextureOp::Create);
  CHECK(seen[0].id == a);
  CHECK(seen[0].pixels.size() == 64);
  CHECK(seen[1].kind == TextureOp::Update);
  CHECK(seen[1].x == 1);
  CHECK(seen[1].w == 2);
  CHECK(seen[1].pixels.size() == 16);
  CHECK(seen[0].sequence < seen[1].sequence);
  CHECK(seen[1].sequence == f1.opSequence());

  CHECK(drainKinds(ex, f2.opSequence()) == std::vector{TextureOp::Destroy});
  CHECK(drainKinds(ex, f2.opSequence()).empty());
}

TEST_CASE("RGBA8 pixels arrive premultiplied") {
  FrameExchange ex(2);
  const std::vector<std::byte> px{std::byte{200}, std::byte{100}, std::byte{50}, std::byte{128}};
  ex.createTexture(TextureId{5}, {1, 1, PixelFormat::RGBA8}, px);
  ex.createTexture(TextureId{6}, {1, 1, PixelFormat::R8}, std::span(px).first(1));
  const Frame f = captureAndTake(ex);
  std::vector<std::vector<std::byte>> got;
  ex.drainOps(f.opSequence(), [&](const TextureOp& op) { got.emplace_back(op.pixels.begin(), op.pixels.end()); });
  REQUIRE(got.size() == 2);
  CHECK(got[0] == std::vector{std::byte{100}, std::byte{50}, std::byte{25}, std::byte{128}});
  CHECK(got[1] == std::vector{std::byte{200}});
}

TEST_CASE("frames without texture ops get distinct numbers and the same opSequence") {
  FrameExchange ex(2);
  ex.createTexture(TextureId{5}, kDesc, opaquePixels(4, 4, 1));
  std::vector<Frame> frames;
  for (int i = 0; i < 3; ++i) frames.push_back(captureAndTake(ex));
  CHECK(frames[0].number() < frames[1].number());
  CHECK(frames[1].number() < frames[2].number());
  CHECK(frames[0].opSequence() == frames[1].opSequence());
  CHECK(frames[1].opSequence() == frames[2].opSequence());
  for (const Frame& f : frames) CHECK(ex.markPrepared(f.number()));
}

TEST_CASE("mixed ops every frame keep retained memory bounded while prepare is skipped") {
  // Each frame fully updates A and partly updates B, then is taken and dropped without a drain:
  // every published batch keeps a live op (B's) next to a superseded one (A's).
  FrameExchange ex(2);
  const TextureId a{5}, b{6};
  const TextureDesc descA{256, 256, PixelFormat::RGBA8};
  constexpr std::size_t kFull = 256 * 256 * 4;
  ex.createTexture(a, descA, opaquePixels(256, 256, 0));
  ex.createTexture(b, kDesc, opaquePixels(4, 4, 0));
  const Frame created = captureAndTake(ex);
  CHECK(drainKinds(ex, created.opSequence()).size() == 2);

  std::uint64_t lastSequence = 0;
  std::size_t maxRetained = 0;
  for (int i = 0; i < 100; ++i) {
    ex.updateTexture(a, 0, 0, 256, 256, opaquePixels(256, 256, static_cast<std::uint8_t>(i)));
    ex.updateTexture(b, i % 4, 0, 1, 1, opaquePixels(1, 1, static_cast<std::uint8_t>(i)));
    const Frame f = captureAndTake(ex);
    lastSequence = f.opSequence();
    CHECK(ex.queuedBytes() == kFull + 4u * static_cast<std::size_t>(i + 1));
    maxRetained = std::max(maxRetained, ex.retainedBytesForTest());
  }
  // Live bytes are one full update of A plus 400 bytes of B; one batch is about one full update.
  // Without compaction this would be 100 full updates.
  CHECK(maxRetained <= 6 * kFull);

  std::vector<TextureOp> seen;
  ex.drainOps(lastSequence, [&](const TextureOp& op) { seen.push_back(op); });
  REQUIRE(seen.size() == 101);
  for (std::size_t k = 1; k < seen.size(); ++k) CHECK(seen[k - 1].sequence < seen[k].sequence);
  std::size_t updatesOfA = 0;
  for (std::size_t k = 0; k < seen.size(); ++k) {
    if (seen[k].id != a) {
      CHECK(std::ranges::equal(seen[k].pixels, opaquePixels(1, 1, static_cast<std::uint8_t>(k < 99 ? k : k - 1))));
      continue;
    }
    ++updatesOfA;
    CHECK(std::ranges::equal(seen[k].pixels, opaquePixels(256, 256, 99)));
  }
  CHECK(updatesOfA == 1);
  CHECK(ex.queuedBytes() == 0);
}

TEST_CASE("a compaction the render thread overtakes is dropped and loses no op") {
  // The copy hook drains (as the render thread would) in the middle of the compaction that the
  // third frame's take starts, so the compacted copy must not be swapped in.
  FrameExchange ex(2);
  const TextureId a{5}, b{6};
  const TextureDesc descA{64, 64, PixelFormat::RGBA8};
  ex.createTexture(a, descA, opaquePixels(64, 64, 0));
  ex.createTexture(b, kDesc, opaquePixels(4, 4, 0));
  const Frame created = captureAndTake(ex);
  CHECK(drainKinds(ex, created.opSequence()).size() == 2);

  std::vector<Frame> frames;
  std::vector<std::uint64_t> visited;
  const auto record = [&](const TextureOp& op) { visited.push_back(op.sequence); };
  for (int i = 1; i <= 3; ++i) {
    ex.updateTexture(a, 0, 0, 64, 64, opaquePixels(64, 64, static_cast<std::uint8_t>(i)));
    ex.updateTexture(b, 0, 0, 1, 1, opaquePixels(1, 1, static_cast<std::uint8_t>(i)));
    int hookCalls = 0;
    if (i == 3)
      ex.setCopyHook([&](std::size_t) {
        if (++hookCalls == 1) ex.drainOps(frames[1].opSequence(), record);
      });
    frames.push_back(captureAndTake(ex));
    ex.setCopyHook({});
    if (i == 3) CHECK(hookCalls > 0);  // the third take compacted
  }
  // Frames 1 and 2: A's updates are superseded, B's arrive.
  const std::uint64_t base = created.opSequence();
  CHECK(visited == std::vector<std::uint64_t>{base + 2, base + 4});
  ex.drainOps(frames[2].opSequence(), record);
  CHECK(visited == std::vector<std::uint64_t>{base + 2, base + 4, base + 5, base + 6});
  CHECK(ex.queuedBytes() == 0);
}

TEST_CASE("superseded full updates collapse and queuedBytes reports the queue") {
  FrameExchange ex(2);
  const TextureId id{5};
  const TextureDesc desc{64, 64, PixelFormat::RGBA8};
  ex.createTexture(id, desc, opaquePixels(64, 64, 0));
  CHECK(ex.queuedBytes() == 16384);
  const Frame created = captureAndTake(ex);
  CHECK(drainKinds(ex, created.opSequence()) == std::vector{TextureOp::Create});
  CHECK(ex.queuedBytes() == 0);

  for (int i = 0; i < 10; ++i) ex.updateTexture(id, 0, 0, 64, 64, opaquePixels(64, 64, static_cast<std::uint8_t>(i)));
  CHECK(ex.queuedBytes() == 16384);
  const Frame f = captureAndTake(ex);
  std::vector<TextureOp> seen;
  ex.drainOps(f.opSequence(), [&](const TextureOp& op) {
    seen.push_back(op);
    CHECK(std::vector<std::byte>(op.pixels.begin(), op.pixels.end()) == opaquePixels(64, 64, 9));
  });
  REQUIRE(seen.size() == 1);
  CHECK(seen[0].kind == TextureOp::Update);
  CHECK(seen[0].sequence == f.opSequence());
  CHECK(ex.queuedBytes() == 0);
}

TEST_CASE("full updates every frame stay bounded while prepare is skipped") {
  FrameExchange ex(2);
  const TextureId id{5};
  const TextureDesc desc{64, 64, PixelFormat::RGBA8};
  ex.createTexture(id, desc, opaquePixels(64, 64, 0));
  const Frame created = captureAndTake(ex);
  CHECK(drainKinds(ex, created.opSequence()) == std::vector{TextureOp::Create});

  // Every frame is taken (and so published) and dropped without a drain.
  std::uint64_t lastSequence = 0;
  for (int i = 0; i < 100; ++i) {
    ex.updateTexture(id, 0, 0, 64, 64, opaquePixels(64, 64, static_cast<std::uint8_t>(i)));
    const Frame f = captureAndTake(ex);
    lastSequence = f.opSequence();
    CHECK(ex.queuedBytes() == 16384);
  }
  std::vector<TextureOp> seen;
  ex.drainOps(lastSequence, [&](const TextureOp& op) {
    seen.push_back(op);
    CHECK(std::vector<std::byte>(op.pixels.begin(), op.pixels.end()) == opaquePixels(64, 64, 99));
  });
  REQUIRE(seen.size() == 1);
  CHECK(seen[0].sequence == lastSequence);
  CHECK(ex.queuedBytes() == 0);
}

TEST_CASE("partial updates do not collapse and invalid texture calls queue nothing") {
  FrameExchange ex(2);
  const TextureId id{5};
  ex.createTexture(id, kDesc, opaquePixels(4, 4, 0));
  ex.updateTexture(id, 0, 0, 2, 2, opaquePixels(2, 2, 1));
  ex.updateTexture(id, 2, 2, 2, 2, opaquePixels(2, 2, 2));
  ex.updateTexture(id, 3, 3, 2, 2, opaquePixels(2, 2, 3));       // outside the texture
  ex.updateTexture(id, 0, 0, 2, 2, opaquePixels(1, 1, 4));       // wrong pixel count
  ex.updateTexture(TextureId{6}, 0, 0, 1, 1, opaquePixels(1, 1, 5));  // never created
  ex.createTexture(TextureId::Invalid, kDesc, opaquePixels(4, 4, 6));
  ex.createTexture(TextureId{7}, kDesc, opaquePixels(2, 2, 7));  // wrong pixel count
  CHECK(ex.queuedBytes() == 64 + 16 + 16);
  const Frame f = captureAndTake(ex);
  CHECK(drainKinds(ex, f.opSequence()) == std::vector{TextureOp::Create, TextureOp::Update, TextureOp::Update});
}

TEST_CASE("dropping a frame unprepared loses its draws but not its texture ops") {
  FrameExchange ex(2);
  const TextureId a{5};
  ex.createTexture(a, kDesc, opaquePixels(4, 4, 1));
  ex.updateTexture(a, 0, 0, 1, 1, opaquePixels(1, 1, 2));
  std::optional<Frame> f1 = captureAndTake(ex);
  const std::uint64_t f1Sequence = f1->opSequence();
  f1.reset();

  ex.destroyTexture(a);
  const Frame f2 = captureAndTake(ex);
  std::vector<TextureOp> seen;
  ex.drainOps(f2.opSequence(), [&](const TextureOp& op) { seen.push_back(op); });
  REQUIRE(seen.size() == 3);
  CHECK(seen[0].kind == TextureOp::Create);
  CHECK(seen[1].kind == TextureOp::Update);
  CHECK(seen[1].sequence == f1Sequence);
  CHECK(seen[2].kind == TextureOp::Destroy);
}

TEST_CASE("an external binding is a queued op") {
  FrameExchange ex(2);
  // Any non-null handle, whether VkImageView is a pointer or (32-bit) a uint64_t.
  VkImageView view{};
  const std::uint32_t raw = 0x2000;
  std::memcpy(&view, &raw, sizeof raw);
  ex.bindExternal(TextureId{8}, view, VK_IMAGE_LAYOUT_GENERAL);
  const Frame f = captureAndTake(ex);
  std::vector<TextureOp> seen;
  ex.drainOps(f.opSequence(), [&](const TextureOp& op) { seen.push_back(op); });
  REQUIRE(seen.size() == 1);
  CHECK(seen[0].kind == TextureOp::Bind);
  CHECK(seen[0].id == TextureId{8});
  CHECK(seen[0].view == view);
  CHECK(seen[0].layout == VK_IMAGE_LAYOUT_GENERAL);
}

TEST_CASE("an out-of-order prepare is refused") {
  FrameExchange ex(2);
  CHECK(ex.markPrepared(5));
  CHECK(ex.markPrepared(5));
  CHECK_FALSE(ex.markPrepared(4));
  CHECK(ex.markPrepared(6));
}

TEST_CASE("frames are pooled") {
  FrameExchange ex(2);
  for (int i = 0; i < 100; ++i) {
    const Frame f = captureAndTake(ex);
    CHECK_FALSE(f.empty());
  }
  CHECK(ex.framesAllocated() <= 4);

  // More outstanding frames than the pool keeps allocate, and each is counted.
  std::vector<Frame> held;
  for (int i = 0; i < 6; ++i) held.push_back(captureAndTake(ex));
  CHECK(ex.framesAllocated() == 6);
}

TEST_CASE("a frame outlives its exchange safely") {
  Frame frame;
  {
    FrameExchange ex(2);
    ex.createTexture(TextureId{5}, kDesc, opaquePixels(4, 4, 1));
    DrawList list = makeList(1);
    const FrameOutput out = outputFor(WindowId{2}, list);
    ex.capture(std::span(&out, 1));
    frame = ex.take();
    // An open frame the exchange still holds is freed with it.
    ex.capture(std::span(&out, 1));
  }
  CHECK_FALSE(frame.empty());
  CHECK(frame.windows().size() == 1);
  CHECK(FrameAccess::pool(frame) != nullptr);
  Frame moved = std::move(frame);
  CHECK(frame.empty());  // NOLINT(bugprone-use-after-move): a moved-from Frame is empty
  CHECK_FALSE(moved.empty());
}

TEST_CASE("a UI thread and a render thread exchange 2000 frames") {
  constexpr int kFrames = 2000;
  constexpr TextureId kId{5};       // created, partly updated and destroyed on most frames
  constexpr TextureId kFullId{6};   // fully updated on every third frame, so collapse runs too
  constexpr int kFull = 32;          // its size, so its superseded bytes outweigh the live ones
  const TextureDesc desc{4, 4, PixelFormat::RGBA8};
  const TextureDesc fullDesc{kFull, kFull, PixelFormat::RGBA8};
  FrameExchange ex(2);

  // Pixel bytes of the op with this sequence (alpha 255, so premultiplying keeps them).
  const auto pixelsFor = [](std::uint64_t sequence, int w, int h) {
    return opaquePixels(w, h, static_cast<std::uint8_t>(sequence * 31u));
  };

  // What each sequence is, written by the producer before the frame covering it is handed over
  // and read by the render thread after (preallocated: never reallocated while both run).
  struct Expected {
    TextureOp::Kind kind = TextureOp::Create;
    TextureId id{};
    int x = 0, y = 0, w = 0, h = 0;
  };
  std::vector<Expected> expected(8000);

  // A two-entry hand-off: the producer blocks while both entries are full.
  std::mutex mutex;
  std::condition_variable cv;
  std::array<Frame, 2> slots;
  int head = 0, tail = 0;  // frames pushed and popped
  bool done = false;

  // The render thread's findings, read after join (no doctest assertion off the main thread).
  int framesSeen = 0, failures = 0;
  std::uint64_t opsSeen = 0, opsSuperseded = 0;

  std::thread render([&] {
    std::uint64_t lastNumber = 0, lastSequence = 0, lastOpSequence = 0;
    // Sequences skipped between visited ops may only be superseded full updates of kFullId.
    const auto skipTo = [&](std::uint64_t to) {
      for (std::uint64_t s = lastSequence + 1; s < to; ++s) {
        const Expected& e = expected[static_cast<std::size_t>(s)];
        if (e.kind != TextureOp::Update || e.id != kFullId) ++failures;
        ++opsSuperseded;
      }
    };
    for (;;) {
      Frame frame;
      {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return head != tail || done; });
        if (head == tail) return;
        frame = std::move(slots[static_cast<std::size_t>(tail % 2)]);
        ++tail;
      }
      cv.notify_all();
      ++framesSeen;
      if (frame.empty() || frame.number() <= lastNumber || frame.opSequence() < lastOpSequence) ++failures;
      lastNumber = frame.number();
      lastOpSequence = frame.opSequence();
      const auto captured = FrameAccess::data(frame)->captured();
      if (captured.size() != 1 || captured[0].window != WindowId{1} || captured[0].list.vertices.size() != 1 ||
          captured[0].list.vertices[0].pos.x != static_cast<float>(frame.number()))
        ++failures;
      // Prepare is skipped on seven frames in eight (their ops arrive with the next prepared
      // one), so published batches build up and the UI thread compacts them while this thread
      // takes batches.
      if (frame.number() % 8 != 0) continue;
      if (!ex.markPrepared(frame.number())) ++failures;

      ex.drainOps(frame.opSequence(), [&](const TextureOp& op) {
        ++opsSeen;
        if (op.sequence <= lastSequence || op.sequence > frame.opSequence()) ++failures;
        skipTo(op.sequence);
        lastSequence = op.sequence;
        const Expected& e = expected[static_cast<std::size_t>(op.sequence)];
        if (op.kind != e.kind || op.id != e.id) ++failures;
        if (op.kind == TextureOp::Destroy) {
          if (!op.pixels.empty()) ++failures;
        } else if (op.x != e.x || op.y != e.y || op.w != e.w || op.h != e.h ||
                   !std::ranges::equal(op.pixels, pixelsFor(op.sequence, e.w, e.h))) {
          ++failures;
        }
      });
      // Ops after the last visited one up to opSequence can only have been superseded.
      skipTo(frame.opSequence() + 1);
      lastSequence = frame.opSequence();
    }
  });

  DrawList list;
  list.vertices.resize(1);
  std::uint64_t sequence = 0;
  const auto expect = [&](TextureOp::Kind kind, TextureId id, int x, int y, int w, int h) {
    expected[static_cast<std::size_t>(++sequence)] = {kind, id, x, y, w, h};
    return sequence;
  };
  ex.createTexture(kFullId, fullDesc, pixelsFor(expect(TextureOp::Create, kFullId, 0, 0, kFull, kFull), kFull, kFull));
  for (int i = 1; i <= kFrames; ++i) {
    if (i % 5 != 0) {
      ex.createTexture(kId, desc, pixelsFor(expect(TextureOp::Create, kId, 0, 0, 4, 4), 4, 4));
      ex.updateTexture(kId, 1, 2, 2, 2, pixelsFor(expect(TextureOp::Update, kId, 1, 2, 2, 2), 2, 2));
      ex.destroyTexture(kId);
      expect(TextureOp::Destroy, kId, 0, 0, 0, 0);
      if (i % 3 == 0)
        ex.updateTexture(kFullId, 0, 0, kFull, kFull,
                         pixelsFor(expect(TextureOp::Update, kFullId, 0, 0, kFull, kFull), kFull, kFull));
    }
    list.vertices[0].pos.x = static_cast<float>(i);
    const FrameOutput out = outputFor(WindowId{1}, list);
    ex.capture(std::span(&out, 1));
    Frame frame = ex.take();
    {
      std::unique_lock lock(mutex);
      cv.wait(lock, [&] { return head - tail < 2; });
      slots[static_cast<std::size_t>(head % 2)] = std::move(frame);
      ++head;
    }
    cv.notify_all();
  }
  {
    const std::scoped_lock lock(mutex);
    done = true;
  }
  cv.notify_all();
  render.join();

  CHECK(framesSeen == kFrames);
  CHECK(failures == 0);
  CHECK(opsSeen + opsSuperseded == sequence);
  CHECK(sequence == 1 + 3u * (kFrames - kFrames / 5) + 533);  // 533 frames are 3k and not 5k
  CHECK(ex.queuedBytes() == 0);
  CHECK(ex.framesAllocated() <= 4);
}

TEST_CASE("the render thread keeps draining and dropping frames while a large update is copied") {
  // Counted, not timed: the copy hook stops the UI thread inside a 4096 x 4096 RGBA8 full
  // update's copy and lets the render thread run its critical sections (a drain that swaps in a
  // published batch, frame releases) before the copy goes on. Had the copy held the exchange's
  // mutex, the render thread would find it taken.
  constexpr int kSize = 4096;
  const TextureId small{5}, big{6};
  FrameExchange ex(2);
  ex.createTexture(big, {kSize, kSize, PixelFormat::RGBA8}, opaquePixels(kSize, kSize, 0));
  const Frame bigCreated = captureAndTake(ex);
  CHECK(drainKinds(ex, bigCreated.opSequence()) == std::vector{TextureOp::Create});

  // Three frames with a small op each, taken before the large update and drained during it.
  std::vector<Frame> early;
  ex.createTexture(small, kDesc, opaquePixels(4, 4, 1));
  early.push_back(captureAndTake(ex));
  for (int i = 0; i < 2; ++i) {
    ex.updateTexture(small, 0, 0, 1, 1, opaquePixels(1, 1, static_cast<std::uint8_t>(i)));
    early.push_back(captureAndTake(ex));
  }

  std::mutex mutex;
  std::condition_variable cv;
  bool go = false, finished = false;
  int hookCalls = 0;
  // Render-thread results, read after join.
  bool mutexWasFree = false;
  std::uint64_t opsDrained = 0;
  int framesDropped = 0;

  std::thread render([&] {
    {
      std::unique_lock lock(mutex);
      cv.wait(lock, [&] { return go; });
    }
    // Only use the exchange's blocking paths when its mutex is free, so a regression fails here
    // instead of deadlocking.
    mutexWasFree = ex.mutexFreeForTest();
    if (mutexWasFree) {
      for (Frame& f : early) {
        ex.drainOps(f.opSequence(), [&](const TextureOp&) { ++opsDrained; });
        f = Frame{};  // returns the frame to the pool, under the mutex
        ++framesDropped;
      }
    }
    {
      const std::scoped_lock lock(mutex);
      finished = true;
    }
    cv.notify_all();
  });

  ex.setCopyHook([&](std::size_t copied) {
    ++hookCalls;
    if (hookCalls != 2) return;  // mid-copy: one chunk done, many to go
    CHECK(copied < static_cast<std::size_t>(kSize) * kSize * 4);
    {
      const std::scoped_lock lock(mutex);
      go = true;
    }
    cv.notify_all();
    std::unique_lock lock(mutex);
    cv.wait(lock, [&] { return finished; });
  });
  const std::vector<std::byte> bigPixels = opaquePixels(kSize, kSize, 7);
  ex.updateTexture(big, 0, 0, kSize, kSize, bigPixels);
  ex.setCopyHook({});
  render.join();

  CHECK(hookCalls == 64);  // 64 MiB in 1 MiB chunks
  CHECK(mutexWasFree);
  CHECK(opsDrained == 3);
  CHECK(framesDropped == 3);

  const Frame f = captureAndTake(ex);
  std::vector<TextureOp> seen;
  ex.drainOps(f.opSequence(), [&](const TextureOp& op) {
    seen.push_back(op);
    CHECK(std::ranges::equal(op.pixels, bigPixels));
  });
  REQUIRE(seen.size() == 1);
  CHECK(seen[0].kind == TextureOp::Update);
  CHECK(ex.queuedBytes() == 0);
}

TEST_CASE("SlotRing aligns, resets and reports growth") {
  SlotRing ring(1024);
  CHECK(ring.capacity() == 1024);
  CHECK(ring.allocate(48, 256) == 0);
  CHECK(ring.allocate(48, 256) == 256);
  CHECK(ring.overflowNeeded() == 0);
  CHECK(ring.allocate(900, 256) == UINT64_MAX);
  CHECK(ring.overflowNeeded() == 2048);
  ring.reset();
  CHECK(ring.capacity() == 2048);
  CHECK(ring.overflowNeeded() == 0);
  CHECK(ring.allocate(48, 256) == 0);
}
