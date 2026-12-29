// PropertyGrid: arrays. The count and "+" bar of an Array row, its element rows (paged) and
// footers, the structural edits (insert, remove, move) and how expansion follows the elements,
// the element grip's drag, and the row menu's array items.
#include <algorithm>
#include <any>
#include <charconv>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "menu_detail.hpp"
#include "property_grid_internal.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

using Scope = detail::PropertyScope;
using Kind = PropertyEdit::Kind;

// Whether `p` lies under `prefix` (or is it).
bool under(const std::vector<std::string>& prefix, const std::vector<std::string>& p) {
    return p.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), p.begin());
}

bool allSame(const std::vector<std::size_t>& sizes) {
    return !sizes.empty() && std::all_of(sizes.begin(), sizes.end(), [&](std::size_t s) { return s == sizes[0]; });
}

}  // namespace

// ---- PropertyRow: elements ----

PropertyRow* PropertyRow::arrayRow() const { return ctx_.orphaned_ ? nullptr : arrayRow_; }

std::optional<Rect> PropertyRow::grip() const {
    const PropertyRow* array = arrayRow();
    if (!array || depth_ == 0) return std::nullopt;
    const PropertyDesc& d = array->desc();
    if (!d.array || !d.array->move || !grid_->structureEditable(*array)) return std::nullopt;
    // The indent column before the name (the array's arrow column).
    const Rect b = bounds();
    const float x = b.x + style().padding.left + static_cast<float>(depth_ - 1) * PropertyGrid::kIndent;
    return placed({x, b.y, PropertyGrid::kIndent, b.h});
}

const detail::PropertyElementDrag* PropertyRow::elementDrag(const DragEvent& e) const {
    const auto* el = e.data.value<detail::PropertyElementDrag>(kPropertyElementFormat);
    if (!el || el->grid != grid_ || !elementIndex_) return nullptr;
    const PropertyRow* array = arrayRow();
    if (!array || array->path() != el->array) return nullptr;
    const PropertyDesc& d = array->desc();
    if (!d.array || !d.array->move || !grid_->structureEditable(*array)) return nullptr;
    return el;
}

std::size_t PropertyRow::insertionIndex(const DragEvent& e) const {
    return elementIndex_.value_or(0) + (e.pos.y < bounds().center().y ? 0 : 1);
}

void PropertyRow::clearInsertLine() { grid_->clearInsertLine(*this); }

void PropertyGrid::showInsertLine(const PropertyRow& target, bool above) {
    // Below a row: below its last shown descendant (where the element lands).
    const PropertyRow* at = &target;
    if (!above && area_) {
        const auto& kids = area_->children();
        auto it = std::find_if(kids.begin(), kids.end(), [&](const auto& c) { return c.get() == &target; });
        for (it = it == kids.end() ? it : std::next(it); it != kids.end(); ++it) {
            if (auto* r = dynamic_cast<const PropertyRow*>(it->get())) {
                if (r->ctx_.path().size() <= target.path().size() || !under(target.path(), r->ctx_.path())) break;
                at = r;
                continue;
            }
            // A footer of an array inside the element (a note or "Show 100 more") is still under it.
            const auto f = std::find_if(footers_.begin(), footers_.end(),
                                        [&](const auto& kv) { return kv.second.widget == it->get(); });
            if (f == footers_.end() || f->first.size() <= target.path().size() || !under(target.path(), f->first))
                break;
        }
    }
    InsertLine line{target.path(), at->path(), above};
    if (insertLine_ && insertLine_->row == line.row && insertLine_->above == line.above) {
        insertLine_->target = std::move(line.target);
        return;
    }
    if (insertLine_)
        if (PropertyRow* old = rowFor(insertLine_->row)) old->invalidatePaint();
    insertLine_ = std::move(line);
    if (PropertyRow* now = rowFor(insertLine_->row)) now->invalidatePaint();
}

void PropertyGrid::clearInsertLine(const PropertyRow& target) {
    if (!insertLine_ || insertLine_->target != target.path()) return;
    if (PropertyRow* old = rowFor(insertLine_->row)) old->invalidatePaint();
    insertLine_.reset();
}

// ---- PropertyGrid: reading arrays ----

bool PropertyGrid::structureEditable(const PropertyRow& row) const {
    return !readOnly_ && !inTeardownHook_ && !row.ctx_.orphaned_ && !row.desc().meta.readOnly && set_ &&
           set_->objects > 0;
}

bool PropertyGrid::readSizes(PropertyRow& row) {
    const std::shared_ptr<bool> alive = alive_;
    PropertyEditorContext& c = row.ctx_;
    if (row.sizesFresh_) {  // read by this reconcile's build
        c.values_.assign(c.objectCount(), PropertyValue{});
        c.mixed_ = row.sizes_.size() > 1 && !allSame(row.sizes_);
        c.error_.reset();
        return true;
    }
    const std::shared_ptr<bool> token = c.alive_;
    const std::shared_ptr<const PropertyDesc> d = c.desc_;  // size() stays alive while it runs
    const std::size_t n = c.objectCount();
    std::vector<std::size_t> sizes(n, 0);
    std::optional<detail::PropertyError> error;
    if (row.expandable() && d->array && d->array->size) {
        const std::shared_ptr<const PropertyArray> a = d->array;
        for (std::size_t o = 0; o < n && !error; ++o) {
            try {
                sizes[o] = a->size(o);
            } catch (...) {
                error = detail::propertyError(std::current_exception());
            }
            if (lost(this, alive)) return false;
            if (!*token || c.desc_ != d) return true;  // gone, or replaced by user code
        }
    }
    c.values_.assign(n, PropertyValue{});
    c.mixed_ = !error && n > 1 && !allSame(sizes);
    row.sizesFresh_ = !error;  // a rebuild this refresh triggers reads no size again
    c.error_ = std::move(error);
    row.sizes_ = std::move(sizes);
    return true;
}

bool PropertyGrid::collectArray(const std::shared_ptr<const PropertyDesc>& desc, const Path& path, std::size_t depth,
                                bool rereadKids, std::vector<Node>& out, std::size_t mark, std::uint64_t gen,
                                bool& kidMatch) {
    const std::shared_ptr<bool> alive = alive_;
    const bool filtering = !filter_.empty();
    const std::shared_ptr<const PropertyArray> a = desc->array;  // stays alive while its calls run
    std::vector<std::size_t> sizes;
    std::vector<std::shared_ptr<detail::PropertyElementDesc>> elems;
    std::optional<detail::PropertyError> error;
    bool cached = false;
    auto it = rows_.find(path);
    const PropertyRow* existing =
        it != rows_.end() && it->second->desc().type == PropertyType::Array && !it->second->ctx_.orphaned_
            ? it->second
            : nullptr;
    auto kept = filtering ? filterKids_.find(path) : filterKids_.end();
    if (existing && existing->kidsRead_ && !rereadKids) {
        sizes = existing->builtSizes_;
        elems = existing->elems_;
        error = existing->kidsError_;
        cached = true;
    } else if (kept != filterKids_.end()) {
        sizes = kept->second.sizes;
        elems = kept->second.elems;
        error = kept->second.error;
        cached = true;
    } else if (filtering && searchVisited_ >= kSearchNodeLimit) {
        return true;  // past the search budget: not explored
    }
    bool fresh = false;
    if (!cached && existing && existing->sizesFresh_) {  // just read by this refresh
        sizes = existing->sizes_;
        fresh = true;
    } else if (!cached) {
        sizes.assign(set_ ? set_->objects : 0, 0);
        if (a->size)
            for (std::size_t o = 0; o < sizes.size() && !error; ++o) {
                try {
                    sizes[o] = a->size(o);
                } catch (...) {
                    error = detail::propertyError(std::current_exception());
                }
                if (lost(this, alive) || generation_ != gen) return false;
            }
        // A failed read builds from no sizes, so the next successful one rebuilds.
        if (error) sizes.clear();
        fresh = !error;
    }
    const bool same = !error && allSame(sizes);
    std::size_t pages = 1;
    if (auto p = arrayPages_.find(path); !filtering && p != arrayPages_.end()) {
        // Pages past the end are forgotten (a shrunk array that grows again shows its first page).
        const std::size_t fit = same ? std::max<std::size_t>(1, (sizes[0] + kArrayPage - 1) / kArrayPage) : p->second;
        if (p->second > fit) p->second = fit;
        pages = std::max<std::size_t>(1, p->second);
        if (pages <= 1) arrayPages_.erase(p);
    }
    const std::size_t want = same && a->element ? std::min(sizes[0], pages * kArrayPage) : 0;
    // The elements, read as they are needed (the search budget counts them), and their rows.
    for (std::size_t k = 0; k < want && !error; ++k) {
        if (k >= elems.size()) {
            if (filtering && searchVisited_ >= kSearchNodeLimit) break;
            try {
                auto e = std::make_shared<detail::PropertyElementDesc>(a->element(k), k);
                e->id = std::to_string(k);
                e->refreshLabel(detail::stringsOf(*this));
                elems.push_back(std::move(e));
            } catch (...) {
                error = detail::propertyError(std::current_exception());
            }
            if (lost(this, alive) || generation_ != gen) return false;
            if (error) break;
        }
        const std::size_t at = out.size();
        if (!collect(elems[k], path, depth + 1, rereadKids, out, gen)) {
            if (lost(this, alive) || generation_ != gen) return false;
        }
        if (out.size() > at) {
            out[at].element = k;
            kidMatch = true;
        }
    }
    if (error) {  // no children
        out.resize(mark + 1);
        elems.clear();
        kidMatch = false;
    } else if (!filtering) {
        Node footer;
        footer.path = path;
        footer.depth = depth + 1;
        if (!same && sizes.size() > 1) footer.footer = Node::Footer::Differ;
        else if (same && sizes[0] > want && want > 0) footer.footer = Node::Footer::More;
        if (footer.footer != Node::Footer::No) out.push_back(std::move(footer));
    }
    if (filtering && !cached) filterKids_[path] = KidsRead{nullptr, sizes, elems, error};
    Node& n = out[mark];
    n.sizesFresh = fresh;
    n.sizes = std::move(sizes);
    n.elems = std::move(elems);
    n.kidsRead = true;
    n.kidsError = std::move(error);
    return true;
}

// ---- PropertyGrid: showing arrays ----

void PropertyGrid::buildArrayBar(PropertyRow& row) {
    if (row.bar_) return;
    Row& bar = row.add<Row>();
    bar.setSpacing(6);
    row.count_ = &bar.add<Label>("");
    row.count_->setTag("property-note");
    Button& plus = bar.add<Button>("+");
    plus.layout().crossAlign = Align::Center;
    plus.onClick([this, alive = alive_, path = row.path()] {
        if (!*alive || lost(this, alive)) return;
        // A copy: the edit's hooks may delete the button, and this function with it.
        structuralEdit(Path(path), Structural{Kind::Insert, true, 0, 0});
    });
    row.plus_ = &plus;
    row.bar_ = &bar;
    showArrayCount(row);
}

void PropertyGrid::showArrayCount(PropertyRow& row) {
    if (!row.count_) return;
    const std::vector<std::size_t>& s = row.sizes_;
    const Strings& strings = detail::stringsOf(*this);
    std::string text = !s.empty() && !allSame(s) ? strings.get(StringId::PropertyElementsMixed)
                                                 : strings.plural(StringId::PropertyElements, s.empty() ? 0 : s[0], {});
    if (row.count_->text() != text) {
        detail::OwnText::ruledText(*row.count_, std::move(text));
        row.invalidateLayout();
    }
    if (row.plus_) {
        const PropertyDesc& d = row.desc();
        row.plus_->setVisible(d.array && d.array->insert, Transition::Immediate);
        row.plus_->setEnabled(structureEditable(row));
    }
}

Widget& PropertyGrid::makeFooter(const Node& n, std::size_t index) {
    Widget* w = nullptr;
    if (n.footer == Node::Footer::Differ) {
        Label& l = area_->insert<Label>(index, detail::stringsOf(*this).get(StringId::PropertyArraysDiffer));
        l.setTag("property-note");
        w = &l;
    } else {
        const Strings& strings = detail::stringsOf(*this);
        Button& b = area_->insert<Button>(index, strings.plural(StringId::PropertyShowMore, kArrayPage, {}));
        b.onClick([this, alive = alive_, p = n.path] {
            // A copy: an owed commit's code may delete the button, and this function with it.
            if (*alive && !lost(this, alive)) showMoreElements(Path(p));
        });
        b.layout().crossAlign = Align::Start;
        w = &b;
    }
    w->layout().margin.left = kIndent * static_cast<float>(n.depth + 1);
    return *w;
}

void PropertyGrid::refreshFooterText(const Path& path) {
    const Strings& strings = detail::stringsOf(*this);
    const auto it = footers_.find(path);
    if (it == footers_.end()) return;
    if (auto* note = dynamic_cast<Label*>(it->second.widget))
        detail::OwnText::text(*note, strings.get(StringId::PropertyArraysDiffer));
    else if (auto* more = dynamic_cast<Button*>(it->second.widget))
        detail::OwnText::text(*more, strings.plural(StringId::PropertyShowMore, kArrayPage, {}));
}

void PropertyGrid::showMoreElements(const Path& path) {
    if (inTeardownHook_) return;
    const Scope scope(*this);
    if (!flushOwedCommits(nullptr)) return;
    std::size_t& pages = arrayPages_[path];
    pages = std::max<std::size_t>(pages, 1) + 1;
    reconcile(false, false);
}

bool PropertyGrid::rebuildResizedArrays() {
    const std::shared_ptr<bool> alive = alive_;
    std::vector<Path> stale;
    for (const auto& [p, row] : rows_)
        if (!row->ctx_.orphaned_ && row->kidsRead_ && row->desc().type == PropertyType::Array &&
            row->sizes_ != row->builtSizes_ && !row->ctx_.error_)
            stale.push_back(p);
    if (stale.empty()) return true;
    for (const Path& p : stale) invalidateBranch(p);
    reconcile(false, false);
    return !lost(this, alive);
}

void PropertyGrid::clearFreshSizes() {
    for (const auto& [p, row] : rows_) row->sizesFresh_ = false;
}

void PropertyGrid::invalidateBranch(const Path& path) {
    for (const auto& [p, row] : rows_)
        if (under(path, p)) row->kidsRead_ = false;
    for (auto it = filterKids_.begin(); it != filterKids_.end();) {
        if (under(path, it->first)) it = filterKids_.erase(it);
        else ++it;
    }
}

void PropertyGrid::remapElements(const Path& path,
                                 const std::function<std::optional<std::size_t>(std::size_t)>& map) {
    const auto remap = [&](const Path& p) -> std::optional<Path> {
        if (p.size() <= path.size() || !under(path, p)) return p;
        const std::string& seg = p[path.size()];
        std::size_t k = 0;
        const auto [end, ec] = std::from_chars(seg.data(), seg.data() + seg.size(), k);
        if (ec != std::errc{} || end != seg.data() + seg.size()) return p;
        const std::optional<std::size_t> to = map(k);
        if (!to) return std::nullopt;
        Path q = p;
        q[path.size()] = std::to_string(*to);
        return q;
    };
    std::set<Path> expanded;
    for (const Path& p : expanded_)
        if (std::optional<Path> q = remap(p)) expanded.insert(std::move(*q));
    expanded_ = std::move(expanded);
    std::map<Path, std::size_t> pages;
    for (const auto& [p, n] : arrayPages_)
        if (std::optional<Path> q = remap(p)) pages.emplace(std::move(*q), n);
    arrayPages_ = std::move(pages);
}

// ---- PropertyGrid: structural edits ----

bool PropertyGrid::insertElement(std::span<const std::string> arrayPath, std::size_t index) {
    return structuralEdit(Path(arrayPath.begin(), arrayPath.end()), Structural{Kind::Insert, false, index, 0});
}

bool PropertyGrid::removeElement(std::span<const std::string> arrayPath, std::size_t index) {
    return structuralEdit(Path(arrayPath.begin(), arrayPath.end()), Structural{Kind::Remove, false, index, 0});
}

bool PropertyGrid::moveElement(std::span<const std::string> arrayPath, std::size_t from, std::size_t to) {
    return structuralEdit(Path(arrayPath.begin(), arrayPath.end()), Structural{Kind::Move, false, from, to});
}

void PropertyGrid::remapStructural(const Path& arrayPath, const Structural& op) {
    const std::size_t i = op.index, to = op.to;
    switch (op.kind) {
    case Kind::Insert:
        if (!op.append) remapElements(arrayPath, [i](std::size_t k) -> std::optional<std::size_t> { return k >= i ? k + 1 : k; });
        break;
    case Kind::Remove:
        if (op.append) break;
        remapElements(arrayPath, [i](std::size_t k) -> std::optional<std::size_t> {
            if (k == i) return std::nullopt;
            return k > i ? k - 1 : k;
        });
        break;
    case Kind::Move:
        remapElements(arrayPath, [i, to](std::size_t k) -> std::optional<std::size_t> {
            if (k == i) return to;
            if (i < to && k > i && k <= to) return k - 1;
            if (to < i && k >= to && k < i) return k + 1;
            return k;
        });
        break;
    case Kind::Value: break;
    }
}

PropertyGrid::Structural PropertyGrid::inverse(const Structural& op) {
    switch (op.kind) {
    case Kind::Insert: return Structural{Kind::Remove, op.append, op.index, 0};
    case Kind::Remove: return Structural{Kind::Insert, op.append, op.index, 0};
    case Kind::Move: return Structural{Kind::Move, false, op.to, op.index};
    case Kind::Value: break;
    }
    return op;
}

bool PropertyGrid::structuralEdit(const Path& arrayPath, Structural op) {
    if (inTeardownHook_ || structuralOpen_) return false;
    if (op.kind == Kind::Value || (op.kind == Kind::Move && op.index == op.to)) return false;
    // The array's descriptor when its row is shown and offers the operation.
    const auto lookup = [&]() -> std::shared_ptr<const PropertyDesc> {
        auto it = rows_.find(arrayPath);
        if (it == rows_.end()) return nullptr;
        const PropertyRow& r = *it->second;
        std::shared_ptr<const PropertyDesc> d = r.ctx_.desc_;
        if (d->type != PropertyType::Array || !d->array || !structureEditable(r)) return nullptr;
        const PropertyArray& a = *d->array;
        const bool offered = op.kind == Kind::Insert ? static_cast<bool>(a.insert)
                             : op.kind == Kind::Remove ? static_cast<bool>(a.remove)
                                                       : static_cast<bool>(a.move);
        return offered ? d : nullptr;
    };
    if (!lookup()) return false;
    const std::shared_ptr<bool> alive = alive_;
    const Scope scope(*this);
    // Typed text owed by a blur, then an open edit, go first.
    if (!flushOwedCommits(nullptr) || !commitOpenEdit()) return false;
    const std::shared_ptr<const PropertyDesc> d = lookup();
    if (!d || structuralOpen_) return false;
    const std::shared_ptr<const PropertyArray> a = d->array;  // its functions stay alive while they run
    const std::shared_ptr<const PropertySet> set = set_;      // and the hooks
    const std::size_t n = set->objects;

    // Each object's size (user code; an error propagates before anything changed).
    std::vector<std::size_t> sizes(n, 0);
    if (a->size)
        for (std::size_t o = 0; o < n; ++o) {
            sizes[o] = a->size(o);
            if (lost(this, alive)) return false;
        }
    if (!op.append) {
        if (!allSame(sizes)) return false;
        const std::size_t size = sizes[0];
        if (op.kind == Kind::Insert ? op.index > size
                                    : op.index >= size || (op.kind == Kind::Move && op.to >= size))
            return false;
    }
    const StringId undoName = op.kind == Kind::Insert   ? StringId::PropertyUndoAdd
                              : op.kind == Kind::Remove ? StringId::PropertyUndoRemove
                                                        : StringId::PropertyUndoMove;
    const PropertyEdit edit{op.kind, arrayPath, detail::propertyEditLabel(*this, undoName, labelOf(*d))};

    // One structural edit runs at a time.
    structuralOpen_ = true;
    struct Closer {
        PropertyGrid* grid;
        std::shared_ptr<bool> alive;
        ~Closer() {
            if (*alive) grid->structuralOpen_ = false;
        }
    } closer{this, alive};

    if (set->beginEdit) {
        set->beginEdit(edit);  // a throw: nothing changed, it propagates
        if (lost(this, alive)) return false;
    }
    editBegun.emit(edit);
    if (lost(this, alive)) return false;
    // A failure ends the edit uncommitted: the objects restored where they can be (from the
    // snapshots taken so far), endEdit(false), editEnded(false), the rows rebuilt; then `error`
    // propagates. Removal of the grid on the way stops it (no further hook).
    std::vector<std::any> before;
    const auto fail = [&](const std::exception_ptr& error) {
        if (lost(this, alive)) std::rethrow_exception(error);
        for (std::size_t r = 0; r < before.size(); ++r) {
            try {
                a->restore(r, before[r]);
            } catch (...) {
                // The first error is the one reported.
            }
            if (lost(this, alive)) std::rethrow_exception(error);
        }
        if (set->endEdit) {
            try {
                set->endEdit(edit, false);
            } catch (...) {
                // The first error is the one reported.
            }
            if (lost(this, alive)) std::rethrow_exception(error);
        }
        editEnded.emit(edit, false);
        if (lost(this, alive)) std::rethrow_exception(error);
        structuralOpen_ = false;
        invalidateBranch(arrayPath);
        reconcile(false, true);
        std::rethrow_exception(error);
    };
    // Snapshots, so a failed operation can be undone. A throwing save ends the edit before any
    // operation ran (nothing changed).
    if (a->save && a->restore) {
        before.reserve(n);
        for (std::size_t o = 0; o < n; ++o) {
            std::any snapshot;
            try {
                snapshot = a->save(o);
            } catch (...) {
                before.clear();  // nothing to restore
                fail(std::current_exception());
            }
            if (lost(this, alive)) return false;
            before.push_back(std::move(snapshot));
        }
    }
    // An operation (or a save after them) that removed the grid ends the edit: no further hook
    // runs, but with snapshots it is still one undo entry, as a value edit's would be. Its
    // snapshots after are taken by its first undo (save is user code).
    const auto pushRemoved = [&] {
        if (!*alive || !undoStack_ || !a->save || !a->restore || before.size() != n) return;
        pushUndo(std::make_unique<detail::PropertyUndoCommand>(*this, edit, a, op, std::move(before),
                                                               std::vector<std::any>{}));
    };
    for (std::size_t o = 0; o < n; ++o) {
        try {
            switch (op.kind) {
            case Kind::Insert: a->insert(o, op.append ? sizes[o] : op.index); break;
            case Kind::Remove: a->remove(o, op.index); break;
            case Kind::Move: a->move(o, op.index, op.to); break;
            case Kind::Value: break;
            }
        } catch (...) {
            fail(std::current_exception());
        }
        if (lost(this, alive)) {
            pushRemoved();
            return true;
        }
    }
    // The snapshots after, for the undo entry. A throwing save ends the edit as a failed
    // operation does (the objects restored).
    std::vector<std::any> after;
    if (a->save && a->restore) {
        after.reserve(n);
        for (std::size_t o = 0; o < n; ++o) {
            std::any snapshot;
            try {
                snapshot = a->save(o);
            } catch (...) {
                fail(std::current_exception());
            }
            if (lost(this, alive)) {
                pushRemoved();
                return true;
            }
            after.push_back(std::move(snapshot));
        }
    }

    // The elements' expansion and paging follow them.
    remapStructural(arrayPath, op);
    invalidateBranch(arrayPath);

    // A throwing endEdit still ends the edit: the undo entry, editEnded and the rebuild run,
    // then it propagates. The grid's own endEdit and push are not history moves.
    std::exception_ptr endError;
    {
        const HistoryQuiet quiet(*this);
        if (set->endEdit) {
            try {
                set->endEdit(edit, true);
            } catch (...) {
                endError = std::current_exception();
            }
        }
        // With save and restore the edit is one undo entry.
        if (a->save && a->restore && *alive && undoStack_) {
            try {
                pushUndo(std::make_unique<detail::PropertyUndoCommand>(*this, edit, a, op, std::move(before),
                                                                       std::move(after)));
            } catch (...) {
                if (!endError) endError = std::current_exception();
            }
        }
    }
    if (!lost(this, alive)) editEnded.emit(edit, true);
    if (!lost(this, alive)) {
        structuralOpen_ = false;
        invalidateBranch(arrayPath);
        reconcile(false, true);  // every shown row is refreshed
    }
    if (endError) std::rethrow_exception(endError);
    return true;
}

// ---- The row menu ----

void PropertyGrid::fillArrayMenu(Menu& m, PropertyRow& row, const std::function<void()>& before) {
    const std::shared_ptr<bool> alive = alive_;
    const auto run = [this, alive, &before](Path p, Structural op) {
        return [this, alive, before, path = std::move(p), op] {
            if (before) before();
            if (!*alive || lost(this, alive)) return;
            structuralEdit(Path(path), op);  // a copy: the edit's hooks may delete this function
        };
    };
    using Own = detail::OwnMenuItem;
    bool separated = false;
    const auto separate = [&] {
        if (!std::exchange(separated, true)) m.addSeparator();
    };
    if (PropertyRow* array = row.arrayRow(); array && row.elementIndex_ && array->desc().array) {
        const PropertyArray& a = *array->desc().array;
        const std::size_t i = *row.elementIndex_;
        const std::size_t size = array->builtSizes_.empty() ? 0 : array->builtSizes_[0];
        const bool editable = structureEditable(*array);
        const Path& p = array->path();
        if (a.insert) {
            separate();
            Own::add(m, StringId::PropertyMenuInsertAbove, run(p, Structural{Kind::Insert, false, i, 0}))
                .setEnabled(editable);
        }
        if (a.remove) {
            separate();
            Own::add(m, StringId::PropertyMenuRemove, run(p, Structural{Kind::Remove, false, i, 0}))
                .setEnabled(editable);
        }
        if (a.move) {
            separate();
            Own::add(m, StringId::PropertyMenuMoveUp, run(p, Structural{Kind::Move, false, i, i > 0 ? i - 1 : 0}))
                .setEnabled(editable && i > 0);
            Own::add(m, StringId::PropertyMenuMoveDown, run(p, Structural{Kind::Move, false, i, i + 1}))
                .setEnabled(editable && i + 1 < size);
        }
    }
    const PropertyDesc& d = row.desc();
    if (d.type == PropertyType::Array && row.expandable() && d.array && d.array->insert) {
        separate();
        Own::add(m, StringId::PropertyMenuAdd, run(row.path(), Structural{Kind::Insert, true, 0, 0}))
            .setEnabled(structureEditable(row));
    }
}

}  // namespace wb
