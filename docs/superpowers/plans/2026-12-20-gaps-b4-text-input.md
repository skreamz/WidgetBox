# Gap batch 4 (text input) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Gap 2: max length, input filters and validators, read-only TextField, more keyboard kinds and capitalisation, and the Enter action.

**Architecture:** One edit gate in TextField and in TextEdit's document edit path, through which every user edit passes before it is committed. New fields on TextInputOptions, mapped by the SDL3 props helper.

**Tech Stack:** C++23, SDL3, doctest, CMake/ninja.

**Spec:** docs/superpowers/specs/2026-12-20-gaps-b4-text-input-design.md

## Global Constraints

- Additive: a field with no new options behaves exactly as today, and existing tests pass unchanged.
- A refused edit changes nothing: not the text, the caret, the selection, the undo stack or the preedit state. `rejected` fires once per refused or trimmed edit.
- setText and setDocument from code bypass every check. Undo and redo are never re-checked.
- New enum values and struct fields are appended at the end. Avoid X11 macro names (None, Bool, Status, Success, Always) in public headers.
- CI traps: no implicit int-to-float conversions; no `std::map::at` with a string_view key; no `%zu` in SDL_Log; no range-for over a member of a temporary; watch -Wshadow.

## Review Focus

1. A paste that crosses the max length is trimmed at a grapheme-cluster boundary, never inside an emoji sequence or a combining mark.
2. An IME composition: preedit beyond the limit displays, and the commit is trimmed or refused by the same rules.
3. Undo right after a refused edit undoes the previous accepted edit.
4. Multi-cursor or column edits in TextEdit: one refused cursor refuses the whole edit (it is atomic).
5. ReturnAction::Next on the last focusable widget wraps as Tab does. Done on a phone stops text input.

---

### Task 1: The edit gate (TextField and TextEdit)

**Produces:**
- On both widgets: `setMaxLength(std::size_t)`, `maxLength()`, `setInputFilter(std::function<bool(char32_t)>)`, `setValidator(std::function<bool(std::string_view)>)` and `Signal<> rejected`.
- `struct InputFilter` with static factories `digits()`, `decimal()`, `alphanumeric()`, `hex()` and `noWhitespace()`, each returning `std::function<bool(char32_t)>`. decimal() allows digits, '.', ',' and '-'. Its single-separator and leading-minus rules are enforced through a validator, documented as `InputFilter::decimalValidator()`, or folded into a combined helper; pick one and document it.
- For TextEdit, maxLength counts the whole document's clusters. The validator gets the whole document text, documented as costly on big documents.

- [ ] Tests first, for both widgets:
  - Typing at the limit does nothing and fires rejected.
  - A paste trimmed at a cluster boundary (Review Focus 1).
  - An IME commit trimmed (Review Focus 2).
  - The filter drops typed characters; a mixed paste keeps the passing characters and fires rejected once.
  - The validator refuses and nothing changes: caret, selection and undo depth.
  - Undo after a refusal (Review Focus 3).
  - setText isn't limited.
  - Multi-cursor atomicity (Review Focus 4).
  - Drag-and-drop goes through the gate.
- [ ] Commit `feat(text): max length, input filters and validators`.

### Task 2: Read-only TextField

**Produces:** `TextField& setReadOnly(bool)`, `bool readOnly() const`, matching TextEdit's semantics and docs. acceptsTextInput is false while read-only. The theme state is the same one TextEdit uses.

- [ ] Tests first:
  - Typing, cut, paste, drop and undo do nothing.
  - Selecting and copying work.
  - No text input is requested on focus (fake platform).
  - Turning read-only on while focused stops text input.
  - The theme state is applied.
- [ ] Commit `feat(text): read-only TextField`.

### Task 3: Keyboard kinds, capitalisation and the return-key hint

**Produces:**
- TextInputKind values `Email`, `Url`, `Phone`, `Search` and `Name`.
- `enum class Capitalization : std::uint8_t { Default, Off, Sentences, Words, Characters }`. Off, not None, because of X11.
- `enum class ReturnKey : std::uint8_t { Default, Done, Go, Next, Search, Send }`.
- TextInputOptions fields `capitalization` and `returnKey`.
- TextField: `setInputKind`, `inputKind`, `setCapitalization`, `setAutocorrect`, `setReturnKey(std::optional<ReturnKey>)`. Its textInputOptions() builds from these; password wins.
- The SDL3 props helper maps kinds and capitalisation as in the spec and ignores returnKey, documented. The restart check includes the new fields.

- [ ] Tests first:
  - The props helper's output for every kind and capitalisation, including the Android input types (TYPE_CLASS_PHONE, TYPE_TEXT_VARIATION_URI, TYPE_TEXT_VARIATION_EMAIL_ADDRESS and so on).
  - Password wins over kind.
  - Changing the kind while focused restarts text input.
- [ ] Commit `feat(text): keyboard kinds, capitalisation and return-key hint`.

### Task 4: ReturnAction

**Produces:** `enum class ReturnAction : std::uint8_t { Submit, Next, Done }`, `TextField& setReturnAction(ReturnAction)`, `returnAction()`. The return-key hint follows the action unless setReturnKey overrides it.

- [ ] Tests first:
  - Submit: today's behaviour.
  - Next: submitted, then focus moves to the next Tab stop, wrapping (Review Focus 5).
  - Done: submitted, then focus is cleared and text input stops.
  - A submitted handler that moves focus itself wins: no double move.
- [ ] Commit `feat(text): Enter actions for TextField`.

### Task 5: Examples and docs

- [ ] game_ui chat: max length, ReturnKey::Send, ReturnAction::Done.
- [ ] scene_editor inspector numeric fields: decimal filter and range validator.
- [ ] Any example that fixes up text in `changed` moves to the gate. Delete those workarounds.
- [ ] README and the text input guide: every new API, and the plain statement that SDL3 ignores the return-key label.
- [ ] Full build, full ctest, g++-15 and clang -Werror on the changed files, docs check.
- [ ] Commit `refactor(examples): batch 4 text input; docs`.
