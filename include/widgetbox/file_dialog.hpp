#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Checkbox;
class ComboBox;
class Dropdown;
class Label;
class ListView;
class Splitter;
class StringListModel;
class Strings;
class TableView;
class TextField;
class Window;
namespace detail {
class FileListModel;
}

/// A file open, save or folder dialog drawn by WidgetBox over a FileSystem (file_system.hpp).
/// It is a Dialog (typeName stays "Dialog"; it sets no tag, so hosts can tag it), movable and
/// resizable, with a default card size of {720, 480} (clamped to 90 % of the window as any
/// Dialog's). Where the navigation row needs more, in a language with longer words or in a larger
/// font, the default is as wide as that row needs, with its path field at its preferred width, and
/// follows its texts while the dialog is open; a size set with setCardSize, or by the user, stays.
/// A button of the row, or "Show hidden", whose text is cut all the same (a narrow window) has the
/// text as its tooltip, unless the app gave it one. Most hosts call openFileDialog() below.
///
/// Contents, top to bottom: a navigation row (Back, Forward, Up, the editable path field, Refresh,
/// New Folder in Save and SelectFolder modes, and a "Show hidden" Checkbox); a horizontal Splitter
/// of the places ListView (FileSystem::places(), 160 wide, or the width the user dragged it to, but
/// at most 30 % of the splitter) and the TableView of the folder (Name, stretched to the table's
/// width wherever it is moved; Size, 80, aligned to its end; Modified, 140, FileSystem::formatTime,
/// where a text of its default form "YYYY-MM-DD HH:MM" shows the date in Region::dateFormat, and
/// any other is shown as it is; while Name would be narrower than 100, Modified gives way down to
/// 80 and then Size down to 48, and they get their widths back when there is room); a row with "Name:"
/// and the name ComboBox, completing from the listed names, and the filter Dropdown (shown when
/// FileDialogOptions::filters is not empty); a status Label tagged "file-error" (errorText());
/// then the Open (Save, Select Folder) default button and Cancel. For screen readers the path
/// field is named "Location", the places list "Places", the table's body "Files", the name
/// ComboBox "Name" and the filter Dropdown "File type".
///
/// Listing: the table shows folders first, then files, by name in naturalLess order; a header
/// click sorts by a column (TableView's sorting), and folders stay before files in either
/// direction (the columns' comparators read table().sortOrder()). Hidden entries
/// (FileInfo::hidden) show only while "Show hidden" is checked (FileDialogOptions::showHidden
/// sets it at first). The selected filter hides the files none of its patterns match
/// (matchesFilePattern); folders are never filtered. SelectFolder mode lists folders only.
/// Only the rows in view are bound, so the model's text (sizes, formatted times) is read only for
/// them.
///
/// Navigation is asynchronous: each one asks FileSystem::listDirectory, and the folder shown
/// (directory()) changes when the answer arrives (before navigate() returns for a file system
/// that answers at once). A generation counter keeps only the newest request's answer; an answer
/// that fails keeps the current folder and shows its message in the status label; an answer that
/// arrives after the dialog closed, or was destroyed, is ignored (the dialog's callbacks hold a
/// weak token, never the dialog itself). Listings are requested only from the public calls, the
/// dialog's handlers and afterLayout() (the first listing of a dialog opened through Dialog's
/// open()), never from measure or arrange.
/// - Double click, double tap or Enter on a folder's row enters it; on a file's row it accepts
///   that file in the Open modes, and in Save mode takes its name and saves to it (asking
///   before replacing it, as below).
/// - Backspace, or Alt+Up, with focus in the table goes up; Alt+Left and Alt+Right (anywhere in
///   the dialog) go back and forward, and the other way round right to left, where Back is the
///   button at the right.
/// - The path field shows the folder listed, unless the user edited it since it was last set (an
///   answer that lands while typing keeps the text). Enter commits the text and resolves it
///   against the folder shown: it is stat()ed first: a file is accepted in the Open and Save
///   modes (Save asks before replacing it, as below); a folder, or a path stat() cannot answer
///   for, is navigated to (a listing error such as "No such folder: /nope" then shows in the
///   status label and the folder is kept).
/// - Choosing a place navigates to it; the place matching the folder shown stays selected (a place
///   whose listing failed does not: the selection returns to the shown folder's place, or none).
/// - Going up selects the folder it came from.
///
/// The name field: the table's selection (Single, or Multi in OpenMultiple mode) fills it with the
/// selected files' names (several: each quoted, separated by a space); in SelectFolder mode with
/// the selected folder's name. A quoted name writes a '"' inside it as '""' (OpenMultiple quotes a
/// single name too when it starts with '"'), and typed quoted names are read the same way. Names are
/// typed into the field (letters typed while the table has focus are ItemView's type-ahead over the
/// Name column); Enter in it accepts as the default button does.
///
/// Accepting (acceptCurrent(), the default button, Enter in the name field):
/// - Open and OpenMultiple: the names in the name field (one name, or quoted names), each joined
///   to the folder shown. A single name that is a folder navigates into it; every name must be a
///   file (FileSystem::stat), else the status label shows "No such file: <name>". OpenMultiple
///   accepts every name, Open only one.
/// - Save: the name, with FileDialogOptions::defaultExtension (or the selected filter's first
///   "*.ext" pattern) appended when it has no extension. A name that is an existing folder (as
///   typed, before any extension is appended) is entered instead.
///   An existing file, when confirmOverwrite, asks first (showMessage with "Replace" and
///   "Cancel"): Replace accepts, Cancel keeps the dialog open.
/// - SelectFolder: the first selected folder, else the folder shown.
/// An empty name does nothing. The result (FileDialogResult) holds absolute paths normalised in
/// the file system's style, the selected filter's index and the folder shown; resultReady carries
/// it after `finished` (Dialog's), once per close. Cancel, Escape, a close with Rejected, hiding or
/// removing the open dialog answer accepted = false (with no paths); so does a close with Accepted
/// that acceptCurrent() did not make (nothing was chosen). Destroying the window answers nothing.
///
/// New Folder (Save and SelectFolder modes) makes "New Folder" (or "New Folder 2", 3, ...: the
/// first name not taken) in the folder shown with FileSystem::makeDirectory, lists the folder
/// again and selects it; a refusal shows "Cannot create folder" in the status label.
///
/// Language: every text above is the English one. The dialog shows and speaks those of
/// Context::strings (the StringIds named File..., and DialogCancel), also when they change while it
/// is open; the folder, the selection and what was typed stay. A title in
/// FileDialogOptions::title, the filters' names, column titles given to table().setColumns or
/// addColumn, and other texts the app sets on the dialog's parts stay the app's. A place's
/// PlaceKind and a listing's FileError say which built-in text stands for them. A translated name
/// for a new folder that would not name a folder there (empty, with a separator, a name Windows
/// reserves, ...) gives way to the English one.
class FileDialog : public Dialog {
public:
    /// Builds the dialog (hidden, as any Dialog). `fs` must not be null (std::invalid_argument).
    /// The first listing (FileDialogOptions::startDirectory, else the first place, else the
    /// root) starts when the dialog opens; a dialog opened again lists the folder it showed.
    FileDialog(std::shared_ptr<FileSystem> fs, FileDialogOptions options);
    ~FileDialog() override;

    /// Dialog::open, returning this type; lists the start folder (or the folder shown) once open.
    FileDialog& open();

    /// Lists `directory` (joined to the folder shown when relative) and shows it when the answer
    /// arrives. Ignored while the dialog is closed.
    void navigate(std::string_view directory);
    /// The folder shown (empty until a listing succeeded).
    const std::string& directory() const { return directory_; }
    /// Whether a listing is pending.
    bool loading() const { return loading_; }
    /// Navigate through the history, or to the parent folder. False when there is nowhere to go or
    /// the dialog is closed.
    bool back();
    bool forward();
    bool up();
    /// The entries shown (hidden and filtered ones left out), in the table's display order.
    const std::vector<FileInfo>& entries() const;
    /// The message in the status label (empty when there is none).
    const std::string& errorText() const { return error_; }
    /// What the default button does (see "Accepting").
    void acceptCurrent();

    /// The folder's table. Its columns have the ids "name", "size" and "modified", for
    /// TableView::columnIndex and saved layouts, wherever they are moved and whatever their titles
    /// say. A column a host adds needs another id (or none): the table refuses a second one.
    ///@{
    TableView& table() { return *table_; }
    const TableView& table() const { return *table_; }
    ///@}
    ComboBox& nameField() { return *name_; }
    TextField& pathField() { return *path_; }
    Dropdown& filterBox() { return *filter_; }
    ListView& placesView() { return *places_; }

    /// Emitted after `finished` with the dialog's answer.
    Signal<const FileDialogResult&> resultReady;
    /// Connects fn to resultReady.
    FileDialog& onResultReady(std::function<void(const FileDialogResult&)> fn) {
        resultReady.connect(std::move(fn));
        return *this;
    }
    /// Dialog's setters, returning this type for fluent chains.
    ///@{
    FileDialog& setTitle(std::string t) { Dialog::setTitle(std::move(t)); return *this; }
    FileDialog& setEscapeRejects(bool on) { Dialog::setEscapeRejects(on); return *this; }
    FileDialog& setMovable(bool on) { Dialog::setMovable(on); return *this; }
    FileDialog& setResizable(bool on) { Dialog::setResizable(on); return *this; }
    FileDialog& setCardSize(std::optional<Size> size) { Dialog::setCardSize(size); return *this; }
    ///@}
    /// Dialog::onFinished, returning this type.
    FileDialog& onFinished(std::function<void(int)> fn) {
        finished.connect(std::move(fn));
        return *this;
    }
    /// Widget::setTooltip, returning this type for fluent chains.
    FileDialog& setTooltip(std::string text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    FileDialog& setTooltip(RichText text) {
        Widget::setTooltip(std::move(text));
        return *this;
    }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    FileDialog& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;

protected:
    void afterLayout() override;

private:
    enum class Step { Push, Back, Forward, Stay };
    struct Request {
        std::string path;
        Step step = Step::Push;
        std::string select;  ///< the entry to select once listed
    };

    PathStyle style() const;
    /// Lists the folder shown before a close, else the start folder (see the constructor).
    void listStart();
    /// Starts a listing (user code: the file system may answer at once).
    void request(Request r);
    void listed(std::uint64_t generation, DirectoryListing listing);
    /// Rebuilds the rows from the listing (hidden entries, the filter, the mode).
    void refill();
    /// Shows what `make` gives for the current strings (none: no error), also when they change.
    void setError(std::function<std::string(const Strings&)> make);
    void syncButtons();
    void syncPlaces();
    void placeChosen();
    /// Fits the Name column (found by its id, wherever it was moved) to the table's width:
    /// the other visible columns keep the widths they want, Modified then Size giving way down to
    /// kMinModified and kMinSize while Name is narrower than kMinName.
    void fitNameColumn();
    /// The card width at which no text of the navigation row is cut.
    float barWidth() const;
    /// Gives the parts of the navigation row whose text is cut a tooltip with that text.
    void syncBarTooltips();
    /// Keeps the places pane at most kMaxPlacesFraction of the splitter's width.
    void fitPlaces();
    /// A column was resized by the user (or the host): Size and Modified remember their width.
    void columnResized(std::size_t index);
    /// Calls fn(dialog, args...) while the dialog lives: the children's handlers.
    template <class F>
    auto guarded(F fn) {
        return [alive = std::weak_ptr<FileDialog*>(alive_), fn](auto&&... args) {
            if (const auto p = alive.lock()) fn(**p, args...);
        };
    }
    void selectEntry(std::string_view name);
    /// The table's selection to the name field.
    void selectionToName();
    void activateRow(std::size_t modelRow);
    void submitPath();
    void makeFolder();
    /// Accepts these absolute paths (Save: asks before replacing an existing file).
    void finish(std::vector<std::string> paths);
    void saveTo(std::string path);
    void onDialogFinished(int result);
    bool focusInTable() const;
    /// The file names in the name field (one name, or quoted names).
    std::vector<std::string> typedNames() const;
    /// The selected entries (indices into shown_), in view order.
    std::vector<std::size_t> selectedRows() const;

    std::shared_ptr<FileSystem> fs_;
    FileDialogOptions options_;
    std::vector<FilePlace> placeList_;
    std::string directory_;
    std::string error_;
    std::function<std::string(const Strings&)> makeError_;  ///< error_'s text in a language
    std::vector<FileInfo> all_;     ///< the folder's entries, as listed (the model holds the rows shown)
    mutable std::vector<FileInfo> viewCache_;  ///< entries()
    std::vector<std::string> backStack_, forwardStack_;
    std::optional<Request> pending_;
    std::uint64_t generation_ = 0;
    bool loading_ = false;
    bool listedSinceOpen_ = false;
    bool showHidden_ = false;
    bool syncingPlaces_ = false;
    std::size_t filterIndex_ = 0;
    std::optional<FileDialogResult> answer_;  ///< set by an accept, read by onDialogFinished
    float fittedWidth_ = -1;  ///< the table width the Name column was last fitted to
    float splitWidth_ = -1;   ///< the splitter width the places pane was last fitted to
    float placesWanted_, sizeWanted_, modifiedWanted_;  ///< widths the user chose (or the defaults)
    bool fitting_ = false;    ///< fitNameColumn is setting widths
    std::string pathShown_;   ///< what the path field was last set to (a different text is an edit)
    bool inPlaceChosen_ = false, placesOwed_ = false;  ///< a places sync waits for afterLayout()

    std::shared_ptr<detail::FileListModel> model_;
    std::shared_ptr<StringListModel> placesModel_;
    Button* backButton_ = nullptr;
    Button* forwardButton_ = nullptr;
    Button* upButton_ = nullptr;
    TextField* path_ = nullptr;
    Checkbox* hidden_ = nullptr;
    ListView* places_ = nullptr;
    Splitter* split_ = nullptr;
    TableView* table_ = nullptr;
    ComboBox* name_ = nullptr;
    Dropdown* filter_ = nullptr;
    Label* status_ = nullptr;
    std::array<std::uint64_t, 3> ownColumns_{};  ///< the table's ids of the columns made here
    /// Expires with the dialog: listings, the children's handlers and the overwrite question hold
    /// it weakly.
    std::shared_ptr<FileDialog*> alive_;

    friend FileDialog* openFileDialog(Window&, std::shared_ptr<FileSystem>, FileDialogOptions,
                                      std::function<void(const FileDialogResult&)>);
};

/// Opens a file dialog for `options` in w's overlay. First offers the request to
/// fs->showSystemPickerFor (with w and `done`): when that takes it, no dialog is drawn and null is
/// returned. Otherwise builds a FileDialog, opens it and returns it; `done` (when set) runs once
/// with the result, after `finished`, and the dialog then removes itself (deferred). When the
/// dialog cannot open (a hidden overlay, a window being torn down), it is removed on the next
/// update() and `done` gets accepted = false then; the returned pointer stays valid until that
/// update. When the first listing throws (FileSystem::listDirectory), the dialog is closed and
/// removed (deferred while dispatching) before the exception propagates, and `done` never runs. `fs`
/// must not be null (std::invalid_argument).
FileDialog* openFileDialog(Window& w, std::shared_ptr<FileSystem> fs, FileDialogOptions options,
                           std::function<void(const FileDialogResult&)> done);

/// @}

}  // namespace wb
