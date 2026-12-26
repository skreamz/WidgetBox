// FileDialog and openFileDialog: open, save and folder dialogs drawn over a FileSystem.
#include "widgetbox/file_dialog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/path.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {

constexpr Size kDefaultCard{720, 480};
constexpr float kPlacesWidth = 160;
constexpr float kNameWidth = 240, kSizeWidth = 80, kModifiedWidth = 140;
constexpr float kRowSpacing = 6;
constexpr float kMaxPlacesFraction = 0.3f;  // of the splitter's width
constexpr float kMinName = 100, kMinModified = 80, kMinSize = 48;  // while Name lacks room
constexpr int kMaxFolderSuffix = 10000;
// The table's own columns: the model's columns, and the ids they carry (indexed by them).
constexpr std::size_t kNameColumn = 0, kSizeColumn = 1, kModifiedColumn = 2;
constexpr std::array<const char*, 3> kColumnIds{"name", "size", "modified"};

// Where one of them is now (titles may be translated, columns moved): by its id, or, once a
// host set columns of its own without that id, by what it shows (a visible column first).
std::optional<std::size_t> findColumn(const TableView& table, std::size_t modelColumn) {
    if (const auto i = table.columnIndex(kColumnIds[modelColumn])) return i;
    std::optional<std::size_t> hidden;
    for (std::size_t i = 0; i < table.columnCount(); ++i) {
        if (table.column(i).modelColumn != modelColumn) continue;
        if (table.column(i).visible) return i;
        if (!hidden) hidden = i;
    }
    return hidden;
}

bool isFolder(const FileInfo& e) { return e.kind == FileKind::Directory; }

std::string titleFor(const FileDialogOptions& o) {
    if (!o.title.empty()) return o.title;
    switch (o.mode) {
    case FileDialogMode::Save: return "Save";
    case FileDialogMode::SelectFolder: return "Select Folder";
    default: return "Open";
    }
}

std::string acceptText(FileDialogMode m) {
    switch (m) {
    case FileDialogMode::Save: return "Save";
    case FileDialogMode::SelectFolder: return "Select Folder";
    default: return "Open";
    }
}

std::shared_ptr<FileSystem> requireFs(std::shared_ptr<FileSystem> fs) {
    if (!fs) throw std::invalid_argument("wb::FileDialog: the file system must not be null");
    return fs;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

// A size as shown: bytes below 1024, else one decimal of the largest binary unit that fits,
// computed with integers (locale-free).
std::string formatSize(std::uint64_t size) {
    if (size < 1024) return std::to_string(size) + " B";
    static constexpr const char* kUnits[] = {"KB", "MB", "GB", "TB", "PB", "EB"};
    std::uint64_t unit = 1024;
    std::size_t u = 0;
    while (u + 1 < std::size(kUnits) && size / unit >= 1024) {
        unit *= 1024;
        ++u;
    }
    // Tenths of the unit, rounded half up: the whole part times 10 plus the rounded remainder.
    const std::uint64_t whole = size / unit, rest = size % unit;
    std::uint64_t tenths = whole * 10 + (rest / (unit / 1024) * 10 + 512) / 1024;
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " " + kUnits[u];
}

// A name inside double quotes, a '"' in it doubled.
std::string quoted(const std::string& name) {
    std::string out = "\"";
    for (char c : name) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

// Folders before files; under a descending sort TableView asks less(b, a), so the folder term
// flips to keep folders first.
int folderOrder(const FileInfo& a, const FileInfo& b, bool descending) {
    if (isFolder(a) == isFolder(b)) return 0;
    const bool aFirst = isFolder(a) != descending;
    return aFirst ? -1 : 1;
}

}  // namespace

namespace detail {

// The rows of a file dialog's table: the entries shown, columns Name, Size and Modified.
class FileListModel : public ListModel {
public:
    FileListModel(std::shared_ptr<FileSystem> fs, std::optional<Icon> folderIcon, std::optional<Icon> fileIcon)
        : fs_(std::move(fs)), folderIcon_(std::move(folderIcon)), fileIcon_(std::move(fileIcon)) {}

    std::size_t rowCount() const override { return rows.size(); }
    std::string text(std::size_t row, std::size_t column) const override {
        if (row >= rows.size()) return {};
        const FileInfo& e = rows[row];
        switch (column) {
        case 0: return e.name;
        case 1: return isFolder(e) ? std::string{} : formatSize(e.size);
        case 2: return e.modified ? fs_->formatTime(*e.modified) : std::string{};
        default: return {};
        }
    }
    void textInto(std::size_t row, std::size_t column, std::string& out) const override {
        // The name, the one long text, keeps out's capacity; size and time are formatted.
        if (column == 0 && row < rows.size()) out.assign(rows[row].name);
        else out = text(row, column);
    }
    std::optional<Icon> icon(std::size_t row, std::size_t column) const override {
        if (row >= rows.size() || column != 0) return std::nullopt;
        return isFolder(rows[row]) ? folderIcon_ : fileIcon_;
    }
    void setRows(std::vector<FileInfo> r) {
        rows = std::move(r);
        reset.emit();
    }

    std::vector<FileInfo> rows;

private:
    std::shared_ptr<FileSystem> fs_;
    std::optional<Icon> folderIcon_, fileIcon_;
};

std::string withSaveExtension(std::string path, const FileDialogOptions& options, std::size_t filterIndex,
                              PathStyle style) {
    if (!fileExtension(fileName(path, style)).empty()) return path;
    std::string ext = options.defaultExtension;
    // Else the filter's first pattern, when it is "*.ext".
    if (ext.empty() && filterIndex < options.filters.size() && !options.filters[filterIndex].patterns.empty()) {
        const std::string& p = options.filters[filterIndex].patterns.front();
        if (p.size() > 2 && p[0] == '*' && p[1] == '.' && p.find_first_of("*?", 1) == std::string::npos)
            ext = p.substr(1);
    }
    if (!ext.empty() && ext.front() != '.') ext.insert(ext.begin(), '.');
    path += ext;
    return path;
}

void askReplace(Window& w, const std::string& path, PathStyle style, std::function<void(bool)> answered) {
    const std::string name(fileName(path, style));
    const auto fn = std::make_shared<std::function<void(bool)>>(std::move(answered));
    const Dialog* d = &showMessage(w, "Replace File", "\"" + name + "\" already exists. Do you want to replace it?",
                                  {{"Replace", Dialog::Accepted}, {"Cancel", Dialog::Rejected}},
                                  [fn](int result) {
                                      if (const auto f = std::exchange(*fn, nullptr)) f(result == Dialog::Accepted);
                                  });
    if (d->isOpen()) return;
    if (const auto f = std::exchange(*fn, nullptr)) f(false);  // a hidden overlay: it would never answer
}

}  // namespace detail

FileDialog::FileDialog(std::shared_ptr<FileSystem> fs, FileDialogOptions options)
    : Dialog(titleFor(options)),
      fs_(requireFs(std::move(fs))),
      options_(std::move(options)),
      placesWanted_(kPlacesWidth),
      sizeWanted_(kSizeWidth),
      modifiedWanted_(kModifiedWidth),
      alive_(std::make_shared<FileDialog*>(this)) {
    const FileDialogMode mode = options_.mode;
    const bool makesFolders = mode == FileDialogMode::Save || mode == FileDialogMode::SelectFolder;
    showHidden_ = options_.showHidden;
    filterIndex_ = options_.filters.empty() ? 0 : std::min(options_.filterIndex, options_.filters.size() - 1);
    placeList_ = fs_->places();
    model_ = std::make_shared<detail::FileListModel>(fs_, options_.folderIcon, options_.fileIcon);

    setMovable(true);
    setResizable(true);
    setCardSize(kDefaultCard);
    finished.connect([this](int result) { onDialogFinished(result); });

    // The navigation row.
    auto& nav = add<Row>();
    nav.setSpacing(kRowSpacing);
    backButton_ = &nav.add<Button>("Back");
    backButton_->onClick(guarded([](FileDialog& d) { d.back(); }));
    forwardButton_ = &nav.add<Button>("Forward");
    forwardButton_->onClick(guarded([](FileDialog& d) { d.forward(); }));
    upButton_ = &nav.add<Button>("Up");
    upButton_->onClick(guarded([](FileDialog& d) { d.up(); }));
    path_ = &nav.add<TextField>();
    path_->setAccessibleName("Location");
    path_->layout().stretch = 1;
    path_->onSubmit(guarded([](FileDialog& d, const std::string&) { d.submitPath(); }));
    nav.add<Button>("Refresh").onClick(guarded([](FileDialog& d) {
        if (!d.directory_.empty()) d.request({d.directory_, Step::Stay, {}});
    }));
    if (makesFolders) nav.add<Button>("New Folder").onClick(guarded([](FileDialog& d) { d.makeFolder(); }));
    hidden_ = &nav.add<Checkbox>("Show hidden", showHidden_);
    hidden_->onToggle(guarded([](FileDialog& d, bool on) {
        d.showHidden_ = on;
        d.refill();
    }));

    // The places and the folder.
    auto& split = add<Splitter>(Orientation::Horizontal);
    split_ = &split;
    split.onHandleMoved(guarded([](FileDialog& d, std::size_t) {
        if (const auto sizes = d.split_->sizes(); !sizes.empty()) d.placesWanted_ = sizes.front();
    }));
    split.layout().stretch = 1;
    split.layout().preferred.h = 0;  // takes the room the other rows leave
    places_ = &split.add<ListView>();
    places_->layout().preferred.w = kPlacesWidth;
    places_->setAccessibleName("Places");
    std::vector<std::string> labels;
    for (const FilePlace& p : placeList_) labels.push_back(p.label);
    placesModel_ = std::make_shared<StringListModel>(std::move(labels));
    places_->setModel(placesModel_);
    places_->onSelectionChanged(guarded([](FileDialog& d) { d.placeChosen(); }));

    table_ = &split.add<TableView>();
    table_->layout().stretch = 1;
    table_->body().setAccessibleName("Files");  // the body is the table's node
    const std::shared_ptr<detail::FileListModel> m = model_;
    // Copies of the comparators (TableView::column) may outlive the dialog: they hold it weakly
    // and sort ascending once it is gone.
    auto descending = [alive = std::weak_ptr<FileDialog*>(alive_)] {
        const auto p = alive.lock();
        return p && (*p)->table_->sortOrder() == SortOrder::Descending;
    };
    std::vector<TableColumn> columns(3);
    columns[0].title = "Name";
    columns[0].width = kNameWidth;
    columns[0].less = [m, descending](std::size_t a, std::size_t b) {
        const FileInfo &x = m->rows[a], &y = m->rows[b];
        if (const int f = folderOrder(x, y, descending())) return f < 0;
        return naturalLess(x.name, y.name);
    };
    columns[1].title = "Size";
    columns[1].width = kSizeWidth;
    columns[1].align = Align::End;
    columns[1].less = [m, descending](std::size_t a, std::size_t b) {
        const FileInfo &x = m->rows[a], &y = m->rows[b];
        if (const int f = folderOrder(x, y, descending())) return f < 0;
        if (x.size != y.size) return x.size < y.size;
        return naturalLess(x.name, y.name);
    };
    columns[2].title = "Modified";
    columns[2].width = kModifiedWidth;
    columns[2].less = [m, descending](std::size_t a, std::size_t b) {
        const FileInfo &x = m->rows[a], &y = m->rows[b];
        if (const int f = folderOrder(x, y, descending())) return f < 0;
        if (x.modified != y.modified) return x.modified < y.modified;  // unknown first
        return naturalLess(x.name, y.name);
    };
    for (std::size_t i = 0; i < columns.size(); ++i) columns[i].id = kColumnIds[i];
    table_->setStretchLastColumn(false);
    table_->setColumns(std::move(columns));
    table_->setModel(model_);
    table_->setSelectionMode(mode == FileDialogMode::OpenMultiple ? SelectionMode::Multi : SelectionMode::Single);
    table_->onSelectionChanged(guarded([](FileDialog& d) { d.selectionToName(); }));
    table_->onColumnResized(guarded([](FileDialog& d, std::size_t index) { d.columnResized(index); }));
    table_->onActivated(guarded([](FileDialog& d, ItemKey key) { d.activateRow(static_cast<std::size_t>(key)); }));

    // The name and the filter.
    auto& bottom = add<Row>();
    bottom.setSpacing(kRowSpacing);
    bottom.add<Label>("Name:").layout().crossAlign = Align::Center;
    name_ = &bottom.add<ComboBox>(std::vector<std::string>{}, options_.defaultName);
    name_->setAccessibleName("Name");
    name_->layout().stretch = 1;
    name_->onSubmit(guarded([](FileDialog& d, const std::string&) { d.acceptCurrent(); }));
    std::vector<std::string> filterNames;
    for (const FileFilter& f : options_.filters) filterNames.push_back(f.name);
    filter_ = &bottom.add<Dropdown>(std::move(filterNames));
    filter_->setAccessibleName("File type");
    filter_->setSelected(options_.filters.empty() ? std::nullopt : std::optional<std::size_t>(filterIndex_));
    filter_->setVisible(!options_.filters.empty(), Transition::Immediate);
    filter_->onChange(guarded([](FileDialog& d, std::size_t index) {
        d.filterIndex_ = index;
        d.refill();
    }));

    status_ = &add<Label>(std::string{});
    status_->setTag("file-error");
    status_->setElide(true);

    // The buttons, in Dialog's button row (addButton appends to it).
    auto& buttons = add<Row>();
    buttons.setTag("dialog-buttons");
    buttons.setSpacing(8);
    buttons.layout().crossAlign = Align::End;
    Button& accept = buttons.add<Button>(acceptText(mode));
    accept.setTag("primary");
    accept.onClick(guarded([](FileDialog& d) { d.acceptCurrent(); }));
    buttons.add<Button>("Cancel").onClick(guarded([](FileDialog& d) { d.reject(); }));

    syncButtons();
}

FileDialog::~FileDialog() {
    // Late listings and the children's handlers find nothing from here on.
    alive_.reset();
}

FileDialog& FileDialog::open() {
    Dialog::open();
    if (isOpen() && !listedSinceOpen_) listStart();
    return *this;
}

void FileDialog::listStart() {
    // The folder shown before a close, else the start folder, the first place, the root.
    std::string start = directory_;
    if (start.empty()) start = options_.startDirectory;
    if (start.empty() && !placeList_.empty()) start = placeList_.front().path;
    if (start.empty()) start = style() == PathStyle::Windows ? "C:\\" : "/";
    request({normalizePath(start, style()), Step::Stay, {}});
}

PathStyle FileDialog::style() const { return fs_->pathStyle(); }

void FileDialog::navigate(std::string_view directory) {
    if (!isOpen()) return;
    const std::string path = directory_.empty() ? normalizePath(directory, style())
                                                : joinPath(directory_, directory, style());
    request({path, Step::Push, {}});
}

bool FileDialog::back() {
    if (!isOpen() || backStack_.empty()) return false;
    request({backStack_.back(), Step::Back, {}});
    return true;
}

bool FileDialog::forward() {
    if (!isOpen() || forwardStack_.empty()) return false;
    request({forwardStack_.back(), Step::Forward, {}});
    return true;
}

bool FileDialog::up() {
    if (!isOpen() || directory_.empty()) return false;
    const std::string parent = parentPath(directory_, style());
    if (pathsEqual(parent, directory_, style())) return false;
    request({parent, Step::Push, std::string(fileName(directory_, style()))});
    return true;
}

void FileDialog::request(Request r) {
    if (!isOpen()) return;
    const std::uint64_t gen = ++generation_;
    loading_ = true;
    listedSinceOpen_ = true;
    const std::string path = r.path;
    pending_ = std::move(r);
    const std::weak_ptr<FileDialog*> alive = alive_;
    const std::shared_ptr<FileSystem> fs = fs_;  // kept while it lists
    try {
        fs->listDirectory(path, [alive, gen](DirectoryListing listing) {
            if (const auto p = alive.lock()) (*p)->listed(gen, std::move(listing));
        });
    } catch (...) {
        if (const auto p = alive.lock(); p && generation_ == gen) {
            loading_ = false;
            pending_.reset();
        }
        throw;
    }
}

void FileDialog::listed(std::uint64_t generation, DirectoryListing listing) {
    // Only the newest request's answer, and only while open (closing bumps the generation).
    if (generation != generation_ || !pending_ || !isOpen()) return;
    Request r = std::move(*pending_);
    pending_.reset();
    loading_ = false;
    if (!listing.ok) {
        setError(listing.error.empty() ? "Cannot list " + r.path : std::move(listing.error));
        syncButtons();
        syncPlaces();  // a place whose listing failed does not stay selected
        return;
    }
    switch (r.step) {
    case Step::Push:
        if (!directory_.empty() && !pathsEqual(directory_, r.path, style())) backStack_.push_back(directory_);
        forwardStack_.clear();
        break;
    case Step::Back:
        if (!backStack_.empty()) backStack_.pop_back();
        if (!directory_.empty()) forwardStack_.push_back(directory_);
        break;
    case Step::Forward:
        if (!forwardStack_.empty()) forwardStack_.pop_back();
        if (!directory_.empty()) backStack_.push_back(directory_);
        break;
    case Step::Stay: break;
    }
    directory_ = std::move(r.path);
    all_ = std::move(listing.entries);
    setError({});
    // An edit the user has not committed is kept.
    if (path_->text() == pathShown_) {
        path_->setText(directory_);
        pathShown_ = directory_;
    }
    refill();
    if (!r.select.empty()) selectEntry(r.select);
    syncButtons();
    syncPlaces();
}

void FileDialog::refill() {
    const bool foldersOnly = options_.mode == FileDialogMode::SelectFolder;
    const FileFilter* filter =
        filterIndex_ < options_.filters.size() ? &options_.filters[filterIndex_] : nullptr;
    std::vector<FileInfo> rows;
    rows.reserve(all_.size());
    for (const FileInfo& e : all_) {
        if (e.hidden && !showHidden_) continue;
        if (!isFolder(e)) {
            if (foldersOnly) continue;
            if (filter && !filter->patterns.empty() &&
                std::none_of(filter->patterns.begin(), filter->patterns.end(),
                             [&](const std::string& p) { return matchesFilePattern(e.name, p); }))
                continue;
        }
        rows.push_back(e);
    }
    std::sort(rows.begin(), rows.end(), [](const FileInfo& a, const FileInfo& b) {
        if (const int f = folderOrder(a, b, false)) return f < 0;
        return naturalLess(a.name, b.name);
    });
    std::vector<std::string> names;
    names.reserve(rows.size());
    for (const FileInfo& e : rows) names.push_back(e.name);
    model_->setRows(std::move(rows));
    name_->setItems(std::move(names));
}

const std::vector<FileInfo>& FileDialog::entries() const {
    viewCache_.clear();
    const TableBody& body = table_->body();
    const std::size_t n = body.count();
    viewCache_.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
        if (const auto key = body.keyOfIndex(i); key && *key < model_->rows.size())
            viewCache_.push_back(model_->rows[static_cast<std::size_t>(*key)]);
    return viewCache_;
}

void FileDialog::setError(std::string text) {
    if (text == error_) return;
    error_ = std::move(text);
    status_->setText(error_);
}

void FileDialog::syncButtons() {
    backButton_->setEnabled(!backStack_.empty());
    forwardButton_->setEnabled(!forwardStack_.empty());
    upButton_->setEnabled(!directory_.empty() &&
                          !pathsEqual(parentPath(directory_, style()), directory_, style()));
}

void FileDialog::syncPlaces() {
    // Inside the places list's selectionChanged: the list is changed from afterLayout() instead.
    if (inPlaceChosen_) {
        placesOwed_ = true;
        requestAfterLayout();
        return;
    }
    ItemSelection sel;
    for (std::size_t i = 0; i < placeList_.size(); ++i)
        if (pathsEqual(placeList_[i].path, directory_, style())) {
            sel.add(i, i);
            break;
        }
    if (sel == places_->selection()) return;
    syncingPlaces_ = true;
    places_->setSelection(std::move(sel));
    syncingPlaces_ = false;
}

void FileDialog::placeChosen() {
    if (syncingPlaces_) return;
    const ItemSelection& sel = places_->selection();
    if (sel.empty()) return;
    const ItemKey key = sel.ranges().front().first;
    if (key >= placeList_.size()) return;
    const std::weak_ptr<FileDialog*> alive = alive_;
    inPlaceChosen_ = true;
    try {
        navigate(placeList_[static_cast<std::size_t>(key)].path);  // user code: the listing
    } catch (...) {
        if (alive.lock()) inPlaceChosen_ = false;
        throw;
    }
    if (alive.lock()) inPlaceChosen_ = false;
}

void FileDialog::selectEntry(std::string_view name) {
    const auto& rows = model_->rows;
    for (std::size_t k = 0; k < rows.size(); ++k) {
        if (rows[k].name != name) continue;
        ItemSelection sel;
        sel.add(k, k);
        table_->setSelection(std::move(sel));
        table_->body().setCurrent(k);
        for (std::size_t i = 0; i < table_->body().count(); ++i)
            if (table_->body().keyOfIndex(i) == ItemKey{k}) {
                table_->scrollToIndex(i);
                break;
            }
        return;
    }
}

std::vector<std::size_t> FileDialog::selectedRows() const {
    std::vector<std::size_t> out;
    const ItemSelection& sel = table_->selection();
    if (sel.empty()) return out;
    const TableBody& body = table_->body();
    for (std::size_t i = 0; i < body.count(); ++i)
        if (const auto key = body.keyOfIndex(i); key && sel.contains(*key) && *key < model_->rows.size())
            out.push_back(static_cast<std::size_t>(*key));
    return out;
}

void FileDialog::selectionToName() {
    const bool folders = options_.mode == FileDialogMode::SelectFolder;
    std::vector<std::string> names;
    for (std::size_t r : selectedRows())
        if (isFolder(model_->rows[r]) == folders) names.push_back(model_->rows[r].name);
    if (names.empty()) return;
    // OpenMultiple quotes several names, and one that starts with a quote (it would read back as
    // quoted names).
    if (names.size() == 1 && (options_.mode != FileDialogMode::OpenMultiple || names.front().front() != '"')) {
        name_->setText(names.front());
        return;
    }
    std::string text;
    for (const std::string& n : names) {
        if (!text.empty()) text += ' ';
        text += quoted(n);
    }
    name_->setText(std::move(text));
}

void FileDialog::activateRow(std::size_t modelRow) {
    if (modelRow >= model_->rows.size()) return;
    const FileInfo e = model_->rows[modelRow];
    const std::string path = joinPath(directory_, e.name, style());
    if (isFolder(e)) {
        navigate(path);
        return;
    }
    switch (options_.mode) {
    case FileDialogMode::Open: finish({path}); return;
    case FileDialogMode::OpenMultiple: {
        // The activated file with the rest of a selection holding it; else that file alone.
        std::vector<std::string> paths;
        bool holds = false;
        for (std::size_t r : selectedRows()) {
            if (isFolder(model_->rows[r])) continue;
            holds |= r == modelRow;
            paths.push_back(joinPath(directory_, model_->rows[r].name, style()));
        }
        finish(holds ? std::move(paths) : std::vector<std::string>{path});
        return;
    }
    case FileDialogMode::Save:
        name_->setText(e.name);
        saveTo(path);  // the existing file's own name: no extension appended
        return;
    case FileDialogMode::SelectFolder: return;
    }
}

void FileDialog::submitPath() {
    pathShown_ = path_->text();  // committed: the next listing replaces it
    const std::string_view typed = trim(path_->text());
    if (typed.empty()) return;
    const std::string path = directory_.empty() ? normalizePath(typed, style()) : joinPath(directory_, typed, style());
    const std::weak_ptr<FileDialog*> alive = alive_;
    const std::shared_ptr<FileSystem> fs = fs_;
    const std::optional<FileInfo> info = fs->stat(path);  // user code
    if (!alive.lock()) return;
    if (info && !isFolder(*info) && options_.mode != FileDialogMode::SelectFolder) {
        if (options_.mode == FileDialogMode::Save) saveTo(path);
        else finish({path});
        return;
    }
    navigate(path);
}

std::vector<std::string> FileDialog::typedNames() const {
    const std::string_view text = trim(name_->text());
    std::vector<std::string> out;
    if (text.empty()) return out;
    if (options_.mode != FileDialogMode::OpenMultiple || text.front() != '"') {
        out.emplace_back(text);
        return out;
    }
    // Quoted names: "a" "b c", a '"' inside written '""'. An unterminated name runs to the end.
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] != '"') {
            ++i;  // spaces (or stray text) between names
            continue;
        }
        std::string name;
        for (++i; i < text.size(); ++i) {
            if (text[i] != '"') {
                name += text[i];
            } else if (i + 1 < text.size() && text[i + 1] == '"') {
                name += '"';
                ++i;
            } else {
                ++i;  // the closing quote
                break;
            }
        }
        if (!name.empty()) out.push_back(std::move(name));
    }
    return out;
}

void FileDialog::acceptCurrent() {
    if (!isOpen() || directory_.empty()) return;
    const PathStyle ps = style();
    if (options_.mode == FileDialogMode::SelectFolder) {
        for (std::size_t r : selectedRows())
            if (isFolder(model_->rows[r])) {
                finish({joinPath(directory_, model_->rows[r].name, ps)});
                return;
            }
        finish({normalizePath(directory_, ps)});
        return;
    }
    const std::vector<std::string> names = typedNames();
    if (names.empty()) return;
    const std::weak_ptr<FileDialog*> alive = alive_;
    const std::shared_ptr<FileSystem> fs = fs_;
    if (options_.mode == FileDialogMode::Save) {
        std::string name = names.front();
        // A typed folder is entered, before any extension is appended.
        const std::string bare = joinPath(directory_, name, ps);
        const std::optional<FileInfo> info = fs->stat(bare);  // user code
        if (!alive.lock()) return;
        if (info && isFolder(*info)) {
            name_->setText({});
            navigate(bare);
            return;
        }
        name = detail::withSaveExtension(std::move(name), options_, filterIndex_, ps);
        saveTo(joinPath(directory_, name, ps));
        return;
    }
    std::vector<std::string> paths;
    for (const std::string& n : names) {
        const std::string path = joinPath(directory_, n, ps);
        const std::optional<FileInfo> info = fs->stat(path);  // user code
        if (!alive.lock()) return;
        if (info && isFolder(*info) && names.size() == 1) {
            name_->setText({});
            navigate(path);
            return;
        }
        if (!info || isFolder(*info)) {
            setError("No such file: " + n);
            return;
        }
        paths.push_back(path);
    }
    finish(std::move(paths));
}

void FileDialog::saveTo(std::string path) {
    const std::weak_ptr<FileDialog*> alive = alive_;
    const std::shared_ptr<FileSystem> fs = fs_;
    const std::optional<FileInfo> info = fs->stat(path);  // user code
    if (!alive.lock() || !isOpen()) return;
    if (info && isFolder(*info)) {
        name_->setText({});
        navigate(path);
        return;
    }
    if (info && options_.confirmOverwrite && window()) {
        detail::askReplace(*window(), path, style(), [alive, path](bool replace) {
            if (!replace) return;
            if (const auto p = alive.lock()) (*p)->finish({path});
        });
        return;
    }
    finish({std::move(path)});
}

void FileDialog::finish(std::vector<std::string> paths) {
    if (!isOpen()) return;
    answer_ = FileDialogResult{true, std::move(paths), filterIndex_, directory_};
    const std::weak_ptr<FileDialog*> alive = alive_;
    accept();  // finished, then resultReady (user code)
    if (alive.lock()) answer_.reset();
}

void FileDialog::onDialogFinished(int result) {
    // Pending listings are dropped; the next open lists again.
    ++generation_;
    loading_ = false;
    pending_.reset();
    listedSinceOpen_ = false;
    FileDialogResult r = result == Accepted && answer_ ? std::move(*answer_)
                                                       : FileDialogResult{false, {}, filterIndex_, directory_};
    answer_.reset();
    resultReady.emit(r);
}

void FileDialog::makeFolder() {
    if (!isOpen() || directory_.empty()) return;
    const PathStyle ps = style();
    const std::weak_ptr<FileDialog*> alive = alive_;
    const std::shared_ptr<FileSystem> fs = fs_;
    std::string name, path;
    for (int i = 1; i <= kMaxFolderSuffix; ++i) {
        std::string candidate = i == 1 ? std::string("New Folder") : "New Folder " + std::to_string(i);
        const std::string p = joinPath(directory_, candidate, ps);
        const bool listed = std::any_of(all_.begin(), all_.end(), [&](const FileInfo& e) {
            return pathsEqual(joinPath(directory_, e.name, ps), p, ps);
        });
        if (listed) continue;
        const bool exists = fs->stat(p).has_value();  // user code
        if (!alive.lock()) return;
        if (exists) continue;
        name = std::move(candidate);
        path = p;
        break;
    }
    if (name.empty()) {
        setError("Cannot create folder");
        return;
    }
    const bool made = fs->makeDirectory(path);  // user code
    if (!alive.lock()) return;
    if (!made) {
        setError("Cannot create folder");
        return;
    }
    setError({});
    request({directory_, Step::Stay, name});
}

bool FileDialog::focusInTable() const {
    const Window* win = window();
    for (const Widget* w = win ? win->focusedWidget() : nullptr; w; w = w->parent())
        if (w == table_) return true;
    return false;
}

bool FileDialog::handleEvent(const Event& e) {
    if (const auto* k = std::get_if<KeyEvent>(&e); k && k->down) {
        const Modifiers& m = k->mods;
        const bool plain = !m.shift && !m.ctrl && !m.alt && !m.super;
        const bool altOnly = m.alt && !m.shift && !m.ctrl && !m.super;
        if (altOnly && k->key == Key::Left) {
            back();
            return true;
        }
        if (altOnly && k->key == Key::Right) {
            forward();
            return true;
        }
        if (((plain && k->key == Key::Backspace) || (altOnly && k->key == Key::Up)) && focusInTable()) {
            up();
            return true;
        }
    }
    return Dialog::handleEvent(e);
}

void FileDialog::arrange(Rect r) {
    Dialog::arrange(r);
    // No user code here: the first listing (a dialog opened through Dialog::open), the places
    // pane's and the Name column's fit wait for afterLayout().
    if ((isOpen() && !listedSinceOpen_) || table_->body().bounds().w != fittedWidth_ ||
        split_->bounds().w != splitWidth_ || placesOwed_)
        requestAfterLayout();
}

void FileDialog::afterLayout() {
    Dialog::afterLayout();
    const std::weak_ptr<FileDialog*> alive = alive_;
    if (isOpen() && !listedSinceOpen_) listStart();  // user code: the listing
    if (!alive.lock()) return;
    if (placesOwed_) {
        placesOwed_ = false;
        syncPlaces();  // user code: the places' selectionChanged
        if (!alive.lock()) return;
    }
    fitPlaces();
    fitNameColumn();
}

void FileDialog::fitPlaces() {
    const float w = split_->bounds().w;
    const std::vector<float> sizes = split_->sizes();
    if (w == splitWidth_ || sizes.size() < 2) return;
    splitWidth_ = w;
    const float target = std::max(0.f, std::min(placesWanted_, w * kMaxPlacesFraction));
    if (std::abs(sizes.front() - target) < 0.5f) return;
    split_->setSizes({target, std::max(0.f, w - split_->handleThickness() - target)});
}

void FileDialog::columnResized(std::size_t index) {
    if (fitting_ || index >= table_->columnCount()) return;
    const float width = table_->column(index).width;
    if (index == findColumn(*table_, kSizeColumn)) sizeWanted_ = width;
    else if (index == findColumn(*table_, kModifiedColumn)) modifiedWanted_ = width;
}

void FileDialog::fitNameColumn() {
    const float w = table_->body().bounds().w;
    if (w == fittedWidth_) return;
    fittedWidth_ = w;
    auto shown = [&](std::size_t modelColumn) {
        const std::optional<std::size_t> i = findColumn(*table_, modelColumn);
        return i && table_->column(*i).visible ? *i : npos;
    };
    const std::size_t name = shown(kNameColumn), size = shown(kSizeColumn), modified = shown(kModifiedColumn);
    if (name == npos) return;
    // The other visible columns (a host's own included) at their widths; Modified, then Size,
    // give way while Name lacks room.
    float others = 0;
    for (std::size_t i = 0; i < table_->columnCount(); ++i)
        if (i != name && i != size && i != modified && table_->column(i).visible) others += table_->column(i).width;
    float sizeW = size == npos ? 0 : sizeWanted_, modifiedW = modified == npos ? 0 : modifiedWanted_;
    float lack = kMinName - (w - others - sizeW - modifiedW);
    if (lack > 0 && modified != npos) {
        const float give = std::min(lack, std::max(0.f, modifiedW - kMinModified));
        modifiedW -= give;
        lack -= give;
    }
    if (lack > 0 && size != npos) sizeW -= std::min(lack, std::max(0.f, sizeW - kMinSize));
    const float nameMin = table_->column(name).minWidth;
    const std::weak_ptr<FileDialog*> alive = alive_;
    fitting_ = true;
    struct Reset {
        const std::weak_ptr<FileDialog*>& alive;
        ~Reset() {
            if (const auto p = alive.lock()) (*p)->fitting_ = false;
        }
    } reset{alive};
    // columnResized handlers are user code: each width looks its column up again.
    auto setWidth = [&](std::size_t modelColumn, float width) {
        if (!alive.lock()) return;
        if (const auto i = findColumn(*table_, modelColumn)) table_->setColumnWidth(*i, width);
    };
    if (size != npos) setWidth(kSizeColumn, sizeW);
    if (modified != npos) setWidth(kModifiedColumn, modifiedW);
    setWidth(kNameColumn, std::max(nameMin, w - others - sizeW - modifiedW));
}

FileDialog* openFileDialog(Window& w, std::shared_ptr<FileSystem> fs, FileDialogOptions options,
                           std::function<void(const FileDialogResult&)> done) {
    if (!fs) throw std::invalid_argument("wb::openFileDialog: the file system must not be null");
    if (fs->showSystemPickerFor(w, options, done)) return nullptr;
    auto& d = w.overlay().add<FileDialog>(std::move(fs), std::move(options));
    auto answered = std::make_shared<bool>(false);
    d.onResultReady([&d, answered, onDone = std::move(done)](const FileDialogResult& r) {
        if (*answered) return;
        *answered = true;
        // Deferred (resultReady runs in a dispatch scope); a no-op while being removed.
        d.remove(Transition::Immediate);
        if (onDone) {
            const auto fn = onDone;  // the slot may go with the dialog
            fn(r);
        }
    });
    try {
        d.open();  // user code: the first listing
    } catch (...) {
        // Nothing is owed to `done`; the dialog leaves the modal stack now and the overlay soon.
        *answered = true;
        d.reject();
        d.remove(Transition::Immediate);
        throw;
    }
    // Not opened: nothing would ever finish or remove it.
    if (!d.isOpen())
        w.context().post([alive = std::weak_ptr<FileDialog*>(d.alive_)] {
            if (const auto p = alive.lock()) {
                FileDialog& dialog = **p;
                dialog.resultReady.emit(FileDialogResult{false, {}, dialog.filterIndex_, dialog.directory_});
            }
        });
    return &d;
}

}  // namespace wb
