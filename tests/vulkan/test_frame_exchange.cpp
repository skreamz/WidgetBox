#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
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

TEST_CASE("takeFrame without a render returns an empty frame and keeps texture ops queued") {
  FrameExchange ex(2);
  ex.createTexture(TextureId{5}, kDesc, opaquePixels(4, 4, 1));
  const Frame none = ex.take();
  CHECK(none.empty());
  CHECK(none.windows().empty());

  const Frame next = captureAndTake(ex);
  REQUIRE_FALSE(next.empty());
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
  const auto view = reinterpret_cast<VkImageView>(std::uintptr_t{0x2000});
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
  Frame moved = std::move(frame);
  CHECK(frame.empty());  // NOLINT(bugprone-use-after-move): a moved-from Frame is empty
  CHECK_FALSE(moved.empty());
}

TEST_CASE("a UI thread and a render thread exchange 2000 frames") {
  constexpr int kFrames = 2000;
  constexpr TextureId kId{5};
  const TextureDesc desc{4, 4, PixelFormat::RGBA8};
  FrameExchange ex(2);

  // Pixel bytes of the op with this sequence (alpha 255, so premultiplying keeps them).
  const auto pixelsFor = [](std::uint64_t sequence, int w, int h) {
    return opaquePixels(w, h, static_cast<std::uint8_t>(sequence * 31u));
  };

  // A two-entry hand-off: the producer blocks while both entries are full.
  std::mutex mutex;
  std::condition_variable cv;
  std::array<Frame, 2> slots;
  int head = 0, tail = 0;  // frames pushed and popped
  bool done = false;

  // The render thread's findings, read after join (no doctest assertion off the main thread).
  int framesSeen = 0, failures = 0;
  std::uint64_t opsSeen = 0;

  std::thread render([&] {
    std::uint64_t lastNumber = 0, lastSequence = 0, lastOpSequence = 0;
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
      if (!ex.markPrepared(frame.number())) ++failures;
      const auto captured = FrameAccess::data(frame)->captured();
      if (captured.size() != 1 || captured[0].window != WindowId{1} || captured[0].list.vertices.size() != 1 ||
          captured[0].list.vertices[0].pos.x != static_cast<float>(frame.number()))
        ++failures;

      ex.drainOps(frame.opSequence(), [&](const TextureOp& op) {
        ++opsSeen;
        if (op.sequence != lastSequence + 1 || op.id != kId) ++failures;
        lastSequence = op.sequence;
        switch ((op.sequence - 1) % 3) {
          case 0:
            if (op.kind != TextureOp::Create || op.desc.width != 4 ||
                !std::ranges::equal(op.pixels, pixelsFor(op.sequence, 4, 4)))
              ++failures;
            break;
          case 1:
            if (op.kind != TextureOp::Update || op.x != 1 || op.y != 2 || op.w != 2 || op.h != 2 ||
                !std::ranges::equal(op.pixels, pixelsFor(op.sequence, 2, 2)))
              ++failures;
            break;
          default:
            if (op.kind != TextureOp::Destroy || !op.pixels.empty()) ++failures;
            break;
        }
      });
      if (lastSequence != frame.opSequence()) ++failures;
    }
  });

  DrawList list;
  list.vertices.resize(1);
  std::uint64_t sequence = 0;
  for (int i = 1; i <= kFrames; ++i) {
    if (i % 5 != 0) {
      ex.createTexture(kId, desc, pixelsFor(++sequence, 4, 4));
      ex.updateTexture(kId, 1, 2, 2, 2, pixelsFor(++sequence, 2, 2));
      ex.destroyTexture(kId);
      ++sequence;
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
  CHECK(opsSeen == sequence);
  CHECK(opsSeen == 3u * (kFrames - kFrames / 5));
  CHECK(ex.queuedBytes() == 0);
  CHECK(ex.framesAllocated() <= 4);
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
