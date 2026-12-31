#include "widgetbox/transients.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/easing.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/transform.hpp"

namespace wb {

namespace {

constexpr std::size_t kMinCapacity = 1, kMaxCapacity = 4096;
constexpr std::uint32_t kDefaultSeed = 0x9E3779B9u;
constexpr std::size_t kMaxKinds = 65536;

bool finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

TransientKind sanitized(TransientKind k) {
    const TransientKind d{};
    auto fix = [](float& v, float fallback) {
        if (!std::isfinite(v)) v = fallback;
    };
    fix(k.seconds, d.seconds);
    fix(k.velocity.x, d.velocity.x);
    fix(k.velocity.y, d.velocity.y);
    fix(k.gravity.x, d.gravity.x);
    fix(k.gravity.y, d.gravity.y);
    fix(k.spread, d.spread);
    fix(k.popScale, d.popScale);
    fix(k.popSeconds, d.popSeconds);
    fix(k.fadeFrom, d.fadeFrom);
    fix(k.fontScale, d.fontScale);
    k.spread = std::abs(k.spread);
    k.fadeFrom = std::clamp(k.fadeFrom, 0.f, 1.f);
    if (!(k.fontScale > 0)) k.fontScale = 1;
    return k;
}

// The longest prefix of `text` of at most `max` bytes that ends on a UTF-8 boundary.
std::size_t utf8Prefix(std::string_view text, std::size_t max) {
    if (text.size() <= max) return text.size();
    std::size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0u) == 0x80u) --n;
    return n;
}

}  // namespace

TransientLayer::TransientLayer() : alive_(std::make_shared<bool>(true)) {
    setHitTestVisible(false);
    setAccessibilityHidden(true);  // decoration: its entries are paint, never nodes
    kinds_.emplace_back();
    entries_.resize(kDefaultCapacity);
}

TransientLayer::~TransientLayer() { *alive_ = false; }

TransientKindId TransientLayer::addKind(const TransientKind& k) {
    if (kinds_.size() >= kMaxKinds) return {};
    kinds_.push_back(sanitized(k));
    return static_cast<TransientKindId>(static_cast<std::uint16_t>(kinds_.size() - 1));
}

bool TransientLayer::setKind(TransientKindId id, const TransientKind& k) {
    if (!validKind(id)) return false;
    kinds_[static_cast<std::size_t>(id)] = sanitized(k);
    if (count_ > 0) invalidatePaint();
    return true;
}

TransientLayer& TransientLayer::setCapacity(std::size_t n) {
    n = std::clamp(n, kMinCapacity, kMaxCapacity);
    const std::size_t old = entries_.size();
    if (n == old) return *this;
    std::vector<Entry> next(n);
    const std::size_t keep = std::min(count_, n);
    for (std::size_t j = 0; j < keep; ++j) next[j] = entries_[(head_ + count_ - keep + j) % old];
    entries_.swap(next);
    head_ = 0;
    if (keep != count_) invalidatePaint();
    count_ = keep;
    return *this;
}

TransientLayer& TransientLayer::setProjector(WorldProjector p) {
    // A running projector call holds its own reference.
    projector_ = p ? std::make_shared<const WorldProjector>(std::move(p)) : nullptr;
    return *this;
}

TransientLayer& TransientLayer::setSeed(std::uint32_t s) {
    rng_ = s != 0 ? s : kDefaultSeed;
    return *this;
}

float TransientLayer::nextSpread(float spread) {
    if (!(spread > 0)) return 0;
    std::uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_ = x;
    const float u = static_cast<float>(x >> 8) * (1.f / 16777216.f);  // [0, 1)
    return spread * (2 * u - 1);
}

bool TransientLayer::shownChain() const {
    if (!window()) return false;
    for (const Widget* w = this; w; w = w->parent())
        if (!w->visible()) return false;
    return true;
}

TransientLayer::Entry& TransientLayer::push(Vec2 origin, std::uint16_t kind) {
    if (const float rest = takeRest(); rest > 0) age(rest);  // before now: not the new entry's
    const std::size_t cap = entries_.size();
    std::size_t idx;
    if (count_ < cap) {
        idx = (head_ + count_) % cap;
        ++count_;
    } else {  // the oldest goes
        idx = head_;
        head_ = (head_ + 1) % cap;
    }
    Entry& e = entries_[idx];
    e = Entry{};
    e.origin = origin;
    e.kind = kind;
    e.serial = ++serial_;
    e.extraVx = nextSpread(kinds_[kind].spread);
    return e;
}

void TransientLayer::spawned() {
    invalidatePaint();
    if (shownChain()) {
        paused_ = false;
        startTicking();
    } else {
        paused_ = true;  // the first paint once shown starts the tick
    }
}

bool TransientLayer::project(Vec3 world, Vec2& out) {
    if (!projector_ || !window()) return false;
    const std::shared_ptr<const WorldProjector> projector = projector_;
    const std::shared_ptr<bool> alive = alive_;
    const std::optional<Projection> p = (*projector)(world);  // user code
    if (!*alive) return false;
    Window* win = window();
    if (!win || !p || p->behind || !finite(p->viewport)) return false;
    const Size ls = win->layoutSize();
    const std::optional<Vec2> t = mapFromWindow({p->viewport.x * ls.w, p->viewport.y * ls.h});
    if (!t || !finite(*t)) return false;
    out = *t;
    return true;
}

bool TransientLayer::spawnNumber(Vec2 pos, std::int64_t value, TransientKindId k) {
    if (!finite(pos) || !validKind(k)) return false;
    const auto kind = static_cast<std::uint16_t>(k);
    // '+' and the 20 bytes of INT64_MIN's sign and digits fit kMaxText.
    std::array<char, kMaxText> buf{};
    std::size_t at = 0;
    if (value > 0 && kinds_[kind].plusSign) buf[at++] = '+';
    const auto res = std::to_chars(buf.data() + at, buf.data() + buf.size(), value);
    const auto len = static_cast<std::size_t>(res.ptr - buf.data());
    Entry& e = push(pos, kind);
    e.type = Type::Number;
    e.text = buf;
    e.len = static_cast<std::uint8_t>(len);
    spawned();
    return true;
}

bool TransientLayer::spawnText(Vec2 pos, std::string_view text, TransientKindId k) {
    if (!finite(pos) || !validKind(k) || text.empty()) return false;
    const std::size_t n = utf8Prefix(text, kMaxText);
    Entry& e = push(pos, static_cast<std::uint16_t>(k));
    e.type = Type::Text;
    std::copy_n(text.data(), n, e.text.data());
    e.len = static_cast<std::uint8_t>(n);
    spawned();
    return true;
}

bool TransientLayer::spawnIcon(Vec2 pos, TextureId tex, Rect uv, Size size, TransientKindId k) {
    if (!finite(pos) || !validKind(k) || tex == TextureId::Invalid) return false;
    if (!(std::isfinite(size.w) && std::isfinite(size.h) && size.w > 0 && size.h > 0)) return false;
    Entry& e = push(pos, static_cast<std::uint16_t>(k));
    e.type = Type::Icon;
    e.tex = tex;
    e.uv = uv;
    e.size = size;
    spawned();
    return true;
}

// The world spawns validate first, project (user code) and only then claim a slot, so a throwing
// projector spawns nothing.
bool TransientLayer::spawnNumber(Vec3 world, std::int64_t value, TransientKindId k) {
    Vec2 at{};
    if (!finite(world) || !validKind(k) || !project(world, at)) return false;
    if (!spawnNumber(at, value, k)) return false;
    Entry& e = entries_[(head_ + count_ - 1) % entries_.size()];
    e.isWorld = true;
    e.world = world;
    return true;
}

bool TransientLayer::spawnText(Vec3 world, std::string_view text, TransientKindId k) {
    Vec2 at{};
    if (!finite(world) || !validKind(k) || text.empty() || !project(world, at)) return false;
    if (!spawnText(at, text, k)) return false;
    Entry& e = entries_[(head_ + count_ - 1) % entries_.size()];
    e.isWorld = true;
    e.world = world;
    return true;
}

bool TransientLayer::spawnIcon(Vec3 world, TextureId tex, Rect uv, Size size, TransientKindId k) {
    if (!finite(world) || !validKind(k) || tex == TextureId::Invalid) return false;
    if (!(std::isfinite(size.w) && std::isfinite(size.h) && size.w > 0 && size.h > 0)) return false;
    Vec2 at{};
    if (!project(world, at)) return false;
    if (!spawnIcon(at, tex, uv, size, k)) return false;
    Entry& e = entries_[(head_ + count_ - 1) % entries_.size()];
    e.isWorld = true;
    e.world = world;
    return true;
}

void TransientLayer::reproject() {
    if (reprojecting_) return;  // from inside the projector: the running pass covers it
    const std::shared_ptr<bool> alive = alive_;
    reprojecting_ = true;
    struct Reset {
        TransientLayer* layer;
        const bool& alive;
        ~Reset() {
            if (alive) layer->reprojecting_ = false;
        }
    } reset{this, *alive};
    // Kept alive through the calls, whatever the projector does to this layer.
    const std::shared_ptr<const WorldProjector> projector = projector_;
    bool changed = false;
    // count_, head_ and the ring are read again after each call: the projector may spawn, clear
    // or resize. An entry replaced meanwhile (another serial in its slot) is not written.
    for (std::size_t i = 0; i < count_; ++i) {
        const std::size_t idx = (head_ + i) % entries_.size();
        if (!entries_[idx].isWorld) continue;
        changed = true;
        if (!projector || !window()) {
            entries_[idx].projected = false;
            continue;
        }
        const std::uint64_t serial = entries_[idx].serial;
        const Vec3 world = entries_[idx].world;
        const std::optional<Projection> p = (*projector)(world);  // user code
        if (!*alive) return;
        if (idx >= entries_.size() || entries_[idx].serial != serial) continue;
        Entry& e = entries_[idx];
        e.projected = false;
        Window* win = window();
        if (!win || !p || p->behind || !finite(p->viewport)) continue;
        const Size ls = win->layoutSize();
        const std::optional<Vec2> t = mapFromWindow({p->viewport.x * ls.w, p->viewport.y * ls.h});
        if (!t || !finite(*t)) continue;
        e.origin = *t;
        e.projected = true;
    }
    if (changed) invalidatePaint();
}

void TransientLayer::clear() {
    if (count_ > 0) invalidatePaint();
    count_ = 0;
    head_ = 0;
}

Size TransientLayer::measure(Size available) {
    auto axis = [](float v) { return std::isfinite(v) && v > 0 ? v : 0.f; };
    return {axis(available.w), axis(available.h)};
}

bool TransientLayer::tick(float dt) {
    if (count_ == 0) return false;
    if (!shownChain()) {  // hidden: no ageing; the first paint once shown resumes
        paused_ = true;
        return false;
    }
    return age(dueOf(dt));
}

bool TransientLayer::age(float dt) {
    // Ages every entry and drops the expired ones, keeping the ring contiguous and in order.
    const std::size_t cap = entries_.size();
    std::size_t kept = 0;
    for (std::size_t r = 0; r < count_; ++r) {
        Entry& e = entries_[(head_ + r) % cap];
        e.age += static_cast<double>(dt);
        if (!(e.age < static_cast<double>(kinds_[e.kind].seconds))) continue;  // expired
        if (kept != r) entries_[(head_ + kept) % cap] = e;
        ++kept;
    }
    count_ = kept;
    if (count_ == 0) head_ = 0;
    return count_ > 0;
}

TransientLayer::Placement TransientLayer::placement(std::size_t i) const {
    if (i >= count_) return {};
    return placementOf(entries_[(head_ + i) % entries_.size()]);
}

TransientLayer::Placement TransientLayer::placementOf(const Entry& e) const {
    const TransientKind& k = kinds_[e.kind];
    const double a = e.age;
    Placement out;
    out.age = a;
    const double vx = static_cast<double>(k.velocity.x) + static_cast<double>(e.extraVx);
    const double vy = static_cast<double>(k.velocity.y);
    const double dx = vx * a + 0.5 * static_cast<double>(k.gravity.x) * a * a;
    const double dy = vy * a + 0.5 * static_cast<double>(k.gravity.y) * a * a;
    out.centre = {static_cast<float>(static_cast<double>(e.origin.x) + dx),
                  static_cast<float>(static_cast<double>(e.origin.y) + dy)};
    out.scale = 1;
    if (k.popSeconds > 0 && k.popScale > 0) {
        const float t = static_cast<float>(std::min(a / static_cast<double>(k.popSeconds), 1.0));
        const float eased = Easing(Ease::OutCubic)(t);
        out.scale = k.popScale + (1.f - k.popScale) * eased;
    }
    const double seconds = static_cast<double>(k.seconds);
    const double fadeStart = static_cast<double>(k.fadeFrom) * seconds;
    if (a <= fadeStart)
        out.opacity = 1;
    else if (seconds > fadeStart)
        out.opacity = static_cast<float>(std::clamp(1.0 - (a - fadeStart) / (seconds - fadeStart), 0.0, 1.0));
    else
        out.opacity = 0;
    out.shown = (!e.isWorld || e.projected) && finite(out.centre);
    return out;
}

void TransientLayer::paintContent(Painter& p) {
    Context* ctx = context();
    if (!ctx || count_ == 0) return;
    if (paused_ && shownChain()) {  // shown again (or added to a window): resume ageing
        paused_ = false;
        startTicking();
    }
    const Style& s = style();
    const FontKey font = detail::fontKeyOf(*this);
    const TextOptions o = detail::styledOptions(s, {});
    const float spacing = std::isfinite(s.letterSpacing) ? s.letterSpacing : 0.f;
    TextCache& cache = ctx->textCache();
    FontProvider& fonts = ctx->fonts();
    const std::size_t cap = entries_.size();
    p.pushClip(bounds());
    for (std::size_t i = 0; i < count_; ++i) {  // oldest first: new ones on top
        const Entry& e = entries_[(head_ + i) % cap];
        const Placement at = placementOf(e);
        if (!at.shown || !(at.opacity > 0)) continue;
        const TransientKind& k = kinds_[e.kind];
        const Vec2 c = at.centre;
        const Color color = k.color.a != 0 ? k.color : s.foreground;
        const float size = s.fontSize * k.fontScale;
        if (e.type != Type::Icon && (!detail::drawsText(s, color) || !(size > 0))) continue;
        p.pushOpacity(at.opacity);
        p.pushTransform(Affine2::translation(c) * Affine2::scaling({at.scale, at.scale}) *
                        Affine2::translation({-c.x, -c.y}));
        const std::string_view text(e.text.data(), e.len);
        switch (e.type) {
        case Type::Icon: {
            const Color tint = k.color.a != 0 ? k.color : Color{255, 255, 255, 255};
            p.image(e.tex, {c.x - e.size.w * 0.5f, c.y - e.size.h * 0.5f, e.size.w, e.size.h}, e.uv, tint);
            break;
        }
        case Type::Text: {
            if (text.empty()) break;
            const std::shared_ptr<const GlyphRun> run = cache.shape(fonts, text, font, size, p.scale(), o);
            detail::drawDecoratedRun(p, *ctx, s, {text, font, size, o}, *run,
                                     {c.x - run->size.w * 0.5f, c.y - run->size.h * 0.5f}, color, {}, k.fontScale);
            break;
        }
        case Type::Number: {
            // One cached run per character: a few shapes cover every number.
            std::array<std::shared_ptr<const GlyphRun>, kMaxText> runs;
            // The letter spacing goes between the characters, as one run would place it.
            float w = static_cast<float>(text.size() - 1) * spacing;
            for (std::size_t j = 0; j < text.size(); ++j) {
                runs[j] = cache.shape(fonts, text.substr(j, 1), font, size, p.scale(), o);
                w += runs[j]->size.w;
            }
            float x = c.x - w * 0.5f;
            for (std::size_t j = 0; j < text.size(); ++j) {
                detail::drawDecoratedRun(p, *ctx, s, {text.substr(j, 1), font, size, o}, *runs[j],
                                         {x, c.y - runs[j]->size.h * 0.5f}, color, {}, k.fontScale);
                x += runs[j]->size.w + spacing;
            }
            break;
        }
        }
        p.popTransform();
        p.popOpacity();
    }
    p.popClip();
}

}  // namespace wb
