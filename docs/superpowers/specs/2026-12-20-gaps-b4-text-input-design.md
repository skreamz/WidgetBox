# Gap batch 4: text input — design

Gap 2 of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`. Additive API: a field that sets
none of the new options behaves exactly as today.

## Why

Apps need fields that can't grow past a limit (names, chat lines), that accept only some
characters (numbers, codes), that show text the user may select but not edit, and that bring up
the right phone keyboard (email, web address, phone number, search) with a useful Enter key.
Today the only way is rewriting the text in `changed`, which moves the caret and clears undo.

## Goals, non-goals, anti-goals

- Goals: max length, per-character filters and a whole-text validator that refuse an edit
  cleanly; read-only TextField; more keyboard kinds and capitalisation; what Enter does on a
  field (submit, move to the next field, finish); the same limits on TextEdit where they apply.
- Non-goals: input masks (phone formats such as "(___) ___-____"), autocomplete popups, a
  numeric spin field (separate widgets), and spell checking.
- Anti-goals: an edit that is refused but still moves the caret, changes the selection or adds
  an undo step; a filter that silently drops part of a paste without the app being told.

## Approaches considered

1. **Checks applied before an edit lands** (chosen). Every edit path (typing, IME commit, paste,
   drop, undo/redo excluded) builds the candidate text, and the field applies max length, the
   character filter and the validator before committing. A refused edit changes nothing and
   emits `rejected`.
2. **Fix-ups after an edit** (today's workaround, done by the library). Simpler, but it moves
   the caret and pollutes undo, which is the problem.
3. A separate `MaskedField` widget. Heavier; it duplicates TextField for a subset of the need.

## Design

### 1. Limits, filters and validation (TextField and TextEdit)

- **Max length:** `setMaxLength(std::size_t)`, where 0 means no limit (the default).
  - It counts user-perceived characters (grapheme clusters, the same boundaries the caret
    uses).
  - Typing at the limit does nothing.
  - A paste or IME commit that would exceed it is cut to fit at a cluster boundary, and
    `rejected` fires.
  - IME preedit isn't counted until committed.
  - setText from code isn't limited, so the app stays in control. Document this.
- **Character filter:** `setInputFilter(std::function<bool(char32_t)>)`, plus ready-made
  `InputFilter::digits()`, `decimal()` (digits plus one decimal separator and a leading minus),
  `alphanumeric()`, `hex()` and `noWhitespace()`.
  - Typed characters that fail are dropped.
  - A pasted text keeps only the passing characters, and `rejected` fires if any were dropped.
- **Validator:** `setValidator(std::function<bool(std::string_view candidate)>)` sees the whole
  text an edit would produce. When it returns false, the edit isn't applied at all and
  `rejected` fires. Example: `0 <= value <= 255`.
- **Order:** filter, then max length, then validator.
- **Undo and redo** replay accepted edits only and are never re-checked.
- **`Signal<> rejected`** lets an app give feedback such as a shake or a sound.
- **Accessibility:** a max length is exposed where the accessibility API has the field.

### 2. Read-only TextField

- `TextField::setReadOnly(bool)`, mirroring TextEdit's existing setReadOnly.
- Focus, selection, copy and scrolling work; typing, cut, paste, drop and undo do nothing.
- On phones it shows no keyboard: textInputOptions isn't requested, though selection handles
  still work.
- It gets a ReadOnly look through the theme. Add a ReadOnly widget state if one doesn't exist;
  otherwise use whatever TextEdit uses.

### 3. Keyboard kinds and capitalisation

- **New kinds:** TextInputKind gains `Email`, `Url`, `Phone`, `Search` and `Name`, appended
  after the existing values.
- **New options:** TextInputOptions gains `Capitalization capitalization = Default` (None,
  Sentences, Words, Characters; Default lets the kind decide) and `ReturnKey returnKey =
  Default` (Done, Go, Next, Search, Send), appended at the end.
- **TextField:** `setInputKind(TextInputKind)`, `setCapitalization(...)` and
  `setAutocorrect(bool)`. setPassword stays and is equivalent to the Password kind. The
  combination rules are documented: password wins.
- **SDL3 mapping:**
  - Email and Name map to their SDL text-input types.
  - Url, Phone and Search map to Android input types through the existing Android property,
    and to Text elsewhere.
  - Capitalisation maps to `SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER`.
- **The return key's label:** SDL3 has no way to set it on any platform today. `returnKey` is
  carried to the backend as a hint, and the SDL3 backend ignores it. Document that plainly.
  This is an honest limit of the backend, not a missing option; a backend that supports it can
  apply it.

### 4. What Enter does on a TextField

- `setReturnAction(ReturnAction)`, with `enum class ReturnAction { Submit, Next, Done }`:
  - **Submit** (default): today's behaviour, `submitted` fires.
  - **Next:** `submitted` fires, then focus moves to the next focusable widget in Tab order (on
    phones the keyboard stays up for the next field).
  - **Done:** `submitted` fires, then the field gives up focus, so the keyboard hides on
    phones.
- The return-key hint follows the action unless set explicitly: Next → Next, Done → Done,
  Submit → Default.

### Examples (rule: each batch moves the examples onto its API)

- **game_ui chat input:** a max length, Send as its return key hint, and Done so the keyboard
  closes after sending.
- **scene_editor inspector numeric fields:** decimal filters and range validators, replacing
  any fix-up done in `changed`.
- **Elsewhere:** any example that rewrites a field's text in `changed` to enforce a rule moves
  to filters, max length or validators.

## Left to the builder

- **Where the checks live:** the single place every edit path passes through, so typing, IME
  commit, paste, drag-and-drop, and TextEdit's multi-cursor edits are all covered.
- **Tests, including:**
  - a paste that is cut at a cluster boundary (an emoji with a modifier at the limit);
  - a validator refusing an IME commit;
  - undo after a refused edit, which undoes the previous accepted edit;
  - setText past the limit (not cut);
  - read-only with a drag-and-drop;
  - Next as the last field in Tab order (focus wraps the way Tab wraps);
  - each SDL3 mapping, through the props helper the backend already has.
