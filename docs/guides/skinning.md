# Skinning

WidgetBox lets every part of every widget be drawn from an image, including the parts drawn as shapes (a checkbox's tick, a radio's dot, a slider's track, fill and thumb, a scrollbar's track and thumb, a dropdown's arrow, the focus ring). Skins:

- come from a theme file (`skin`, `mark`, `focus-ring-skin` and their companions) or from code (`Widget::setSkin`), and code wins;
- change per state, each state with its own image and tint, and cross-fade over the state's transition (section 6);
- animate from sprite sheets on the frame clock, looping or once (section 8);
- name textures the host resolves, by name, so a theme can draw an engine's assets, its `VkImage`s or SDL textures (sections 9 and 10);
- render identically on `wb::sdl3` and `wb::vulkan`, crisp at every scale, on desktop and phones (section 11).

An unskinned widget paints exactly as before: the shapes are the fallback whenever no image is set. The types are in `<widgetbox/skin.hpp>` (in the `<widgetbox/widgetbox.hpp>` umbrella). The `widgetbox_skin_gallery` example (`examples/skin_gallery`) skins every game-facing widget from one theme file, through `wb::App` on the SDL3 renderer or, with `--vulkan`, on `wb::vulkan`.

```wbtheme
Button { skin: nine-slice(texture("ui/button"), 4); image-rendering: pixelated; transition: 0.15 }
Button:hover { skin: nine-slice(texture("ui/button-hover"), 4) }
Checkbox::indicator:checked { mark: texture("ui/tick") }
Slider::fill { skin: nine-slice(image("fill.png"), 2); skin-fit: reveal }
Button.flame { skin: frames(texture("ui/flame", 0, 0, 8, 8), 8, 10, 4, loop) }
```

```cpp
ctx.setTextureResolver([&assets](std::string_view name) -> std::optional<wb::TextureRef> {
    if (const Asset* a = assets.find(name)) return wb::TextureRef{.texture = a->id, .textureSize = a->size};
    return std::nullopt;                        // unresolved: the skin draws nothing
});
save.setSkin("", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{255, 220, 120, 255}});
```

## 1. Parts and their names

A part is a named piece of a widget. The names are the widget's `Widget::styleParts()`, the same strings theme selectors use (`Slider::thumb:hover`) and code uses (`setSkin("thumb", wb::WidgetState::Hovered, ...)`). `""` is the widget itself: every widget's own skin covers its bounds.

- **`refresh`.** Appended (batch 9) after `track` to the parts of `ScrollArea`, `TextEdit`, `ItemView` and `GridView`: the pull-to-refresh indicator. Appending it shifts no existing part's index.
- **`track`.** It is appended to the parts of `ScrollArea`, `TextEdit`, `ItemView` (`ListView`, `TreeView`, `TableBody`) and `GridView`: the scrollbar's track, drawn under the thumb only while the bar shows. The built-in rules leave it transparent, and appending it shifts no existing part's index.
- **A shape-drawn glyph is not a part.** It is the part's **mark** (`Style::mark`), so `Checkbox::indicator { skin: ...; mark: ... }` covers the box and the tick. A mark is drawn over its part's box (or over the shape's own square, see the catalogue), stretched, in `mark-tint`.
- **Text parts draw only text**, so they take no image: `placeholder`, `prefix`, `suffix`, `shortcut`, `title`, `line-number`, `line-number-current`, `empty`.
- An unknown part in `setSkin` is ignored; in a theme file it is a selector that matches nothing.

## 2. The catalogue

Every image part and mark. **Box** means the part's skin (or its background fill when it has none); **mark** means the part's mark (or its shape). A box "with span" has a fill extent (section 5). The theming guide's parts table lists what each part's other style fields do.

**Game-facing widgets:**

| Widget | Part | Kind | Where |
|---|---|---|---|
| every widget | `""` | box | its bounds (with its border and focus ring, section 4) |
| `Checkbox` | `indicator` | box and mark | the 16-unit indicator box; the mark is the tick, over the whole box |
| `Checkbox` | `mixed` | box and mark | the indicator box while indeterminate; the mark is the dash |
| `Radio` | `indicator` | box and mark | the indicator box; the mark is the dot |
| `Slider` | `track`, `thumb` | box | the track, the thumb |
| `Switch` | `track`, `thumb` | box | the 36 x 20 track, the 16 x 16 thumb at its place on the track |
| `Slider` | `fill` | box with span | box: the track; span: the value |
| `ProgressBar` | `""` | box | the track |
| `ProgressBar` | `fill` | box with span | box: the content; span: the value, or the moving indeterminate segment |
| `ScrollArea` | `thumb`, `track` | box | each bar's thumb and track (`track` only while its bar shows), over the content or in a scrollbar gutter's room (`setScrollbarGutter`) |
| `ScrollArea` | `refresh` | box and mark | the pull-to-refresh indicator's 32-unit square while the room is open; the mark (the spinner arc, or the image stretched over the square inset by a fifth) turns with the spinner while refreshing. `ListView`, `TreeView`, `TableBody`, `GridView` and `TextEdit` list it too |
| `Dropdown`, `ComboBox` | `arrow` | mark | the chevron's square |
| `TextField`, `NumberField`, `ComboBox` | `selection` | box | each selection rectangle |
| `NumberField` | `fill` | box with span | box: the field; span: the value's fraction |
| `ValueBar` | `""` | box | the track |
| `ValueBar` | `fill`, `lag`, `gain` | box with span | box: the bar; span: each extent |
| `MenuItem` | `check`, `arrow` | mark | the tick (or radio dot), the submenu arrow (its image points right; a right-to-left layout turns it round) |
| `Calendar` | `header`, `weekday`, `day`, `today`, `outside` | box | the header strip, each weekday name's cell, each day's box (its cell inset 1; a day uses one of the last three parts) |
| `TimeField` | `segment` | box | each segment's box (hours, minutes, seconds, AM/PM) |
| `TabBar` | `""`, `tab`, `indicator`, `insert` | box | the strip, each tab, the current tab's bar, the reorder caret |
| `TabBar` | `close` | box and mark | each close button |
| `TabBar` | `overflow` | mark | the overflow chevron |
| `ToolbarOverflow` | `""` | mark | the chevron (its image points right, and a right-to-left layout turns it round; a vertical toolbar draws the same image as it is) |
| `Toast` | `accent`, `close` | box, mark | the accent strip, the close cross |
| `Dialog` | `""`, `card` | box | the scrim, the card |
| `Dialog` | `grip` | mark | the resize grip (its image is for the bottom right corner; a right-to-left layout turns it round, for the bottom left one) |
| `Splitter` | `handle` | box and mark | box: each handle; mark: over the centre line's own rect (not squared) |
| `Image` | `""` | (its texture) | draws its own texture with `image-rendering` |

**Editor widgets:**

| Widget | Part | Kind | Where |
|---|---|---|---|
| `ListView`, `TreeView`, `TableBody` | `thumb`, `track`, `dropIndicator` | box | scrollbars; the drop line, or the item it would drop on |
| `TreeRow` | `branch` | mark | the expander arrow |
| `TableHeader` | `section` | box | each column's section |
| `TableHeader` | `sortArrow` | mark | the sorted column's chevron |
| `GridView` | `thumb`, `track`, `marquee`, `dropIndicator` | box | scrollbars, the rubber band, the drop line or cell |
| `PropertyRow` | `arrow`, `grip` | mark | the expand chevron (its image points right while closed, and a right-to-left layout turns it round; the open one points down in both), a movable element's dots |
| `PropertyRow` | `insert` | box | an element drag's insertion line |
| `PropertyCategory` | `arrow` | mark | the expand chevron (as a `PropertyRow`'s) |
| `ColorPicker` | `preview`, `checker` | box | the old and new swatches, the squares under translucent colours |
| `ColorStrip` | `thumb`, `checker` | box | the handle, the squares under the alpha ramp |
| `ColorButton` | `swatch`, `checker` | box | the swatch, the squares under a translucent colour |
| `ColorArea` | `marker` | mark | the ring at the chosen point |
| `DockDropOverlay` | `preview` | box | where the panels would land |
| `DockDropOverlay` | `marker`, `markerHot` | box and mark | each drop target, the one in use |
| `TextEdit` | `thumb`, `track`, `selection`, `current-line`, `find-match`, `find-current`, `gutter`, `fold`, `direction-mark` | box | scrollbars, each selection rect, the caret's row, each match, the current match, the gutter strip, a folded line's box, a shown direction mark's box |
| `TextEdit` | `fold-marker` | mark | the folding column's arrows |

- **3e touch controls.** `VirtualStick` has the parts `base` and `knob` (circles drawn through the skin helpers: with no skin, `base` is a circle in `palette.surface` at 60% alpha and `knob` one in `palette.primary`; a skin is stretched over the circle's square). `TouchButton` has only its own box (`""`), painted like a Button's with the `WidgetState::Pressed` state while down, plus its text. `ButtonPrompt` icons are marks set through `@prompts` (see the theming guide), not parts.

- The colour is still drawn over a `preview` or `swatch` skin, inset by the part's padding. A `ColorPicker::preview` background paints over the checker pattern (give the preview a transparent background to see the squares through a translucent colour).
- The row, cell and tab focus rings (a view's current row, a grid's current cell, a focused tab bar's current tab) draw `focus-ring-skin` like every other ring (section 4).
- The full catalogue is also data: `tests/core/test_skin_parts.cpp` holds it with a factory per row, and its "the catalogue lists every styled part of every widget" case fails when a widget gains a styled part the catalogue does not list.

## 3. Images: `NineSlice`

Every skin, mark and ring skin is a `NineSlice`:

```cpp
struct NineSlice {
    TextureId texture;  Insets slice;  Size textureSize;  Rect region;
    TextureName name;   float density = 1;  SkinFrames frames;
};
```

- `region` is the sub-rectangle of the texture (an atlas entry) in texture pixels; empty means the whole texture.
- `slice` is the border sizes in texture pixels. The corners keep their size; the edges stretch along one axis and the centre along both. Zero slices stretch the whole image.
- `density` is texture pixels per layout unit, so the corners measure `slice / density` layout units on screen. A 2x asset with 16-pixel corners has `density = 2` and draws 8-unit corners.
- A set `name` wins over `texture`: the texture, its size and the base region come from the name's `TextureRef` (section 9), a set `region` is taken relative to the resolved region's origin, and `density` multiplies the resolved one.
- `frames` makes it a sprite sheet (section 8).
- Hostile values are cleaned (`wb::detail::sanitize`): a density that is not positive and finite gives 1 (capped at 16), the region is clamped to the texture, slices are scaled down to fit the region, the frame count is clamped to [1, 1024] and cut to the frames that fit the texture. Nothing reads outside the texture and nothing draws inverted.
- An image whose name does not resolve, or whose `TextureId` was destroyed, **draws nothing**, not the fallback: a missing asset is visible as missing.

**Marks** are drawn stretched over the mark's box: the part's box for a checkbox, radio or tab close button; the smallest square holding the shape for a chevron or an arrow (`markBox`), with the same centre; the centre line's own rect for a `Splitter` handle. A Splitter's handle mark needs `border-width > 0`, because the line it replaces is drawn `border-width` wide.

## 4. Focus-ring skins

`focus-ring-skin` (`Style::focusRingSkin`) replaces the stroked ring with a nine-slice over the widget's (or the row's, cell's or tab's) bounds **outset by `focus-ring` offset plus width**: the image covers that whole rect, so its centre cell should be transparent.

- It shows exactly when the stroked ring would (the widget has focus, focus moved by keyboard, and the ring's width is positive), also when the ring's colour is transparent.
- It is drawn **untinted** (white) and ignores `focusRing.color`; give the image its own colour.
- It snaps at the middle of a state transition (it does not cross-fade).

## 5. Tints, fits and filters

These are style fields, not image fields, so they cascade independently of which rule set the image: a `:hover { skin-tint: ... }` rule survives a more specific rule that swaps the image.

| Theme property | Style field | Values |
|---|---|---|
| `skin-tint`, `mark-tint` | `skinTint`, `markTint` | a colour multiplying the texels (the vertex colour, straight alpha); white (the default, or `none`) leaves them as they are |
| `skin-fit` | `skinFit` | `stretch` (default) or `reveal` |
| `image-rendering` | `imageFilter` | `smooth` (linear, the default) or `pixelated` (nearest) |

- **Fit** matters for a part with a span (a slider's fill, a progress bar's value, a `ValueBar` bar, `NumberField::fill`). `stretch` lays the skin over the span, so the whole image squeezes into the value. `reveal` lays it over the whole box and clips to the span, so a gradient or a pattern stays put and is uncovered as the value grows (an indeterminate `ProgressBar` reveals its moving segment).
- **Filter.** `pixelated` samples nearest: texel-sharp at whole-number scales, uneven texel widths at fractional ones. `smooth` stays the default. `Image` draws its own texture with its `image-rendering` too.

## 6. Per-state skins and the cross-fade rule

A skin per state is a rule per state:

```wbtheme
Button { skin: nine-slice(texture("ui/btn", 0, 0, 12, 12), 4); transition: 0.15 }
Button:hover { skin: nine-slice(texture("ui/btn", 12, 0, 12, 12), 4) }
Button:pressed { skin: nine-slice(texture("ui/btn", 24, 0, 12, 12), 4); skin-tint: #E0E0E0 }
```

A state change transitions over the style's `transition` seconds, as every style value does (`lerp`):

- **The same image** (equal `NineSlice`) in both states keeps the image, and the tints lerp as colours. Its frame clock keeps running.
- **Different images**, including an image to none or none to an image, cross-fade: the **old look is drawn at full opacity, then the new look over it at the transition's progress**. The old look is the old image, or the part's fill when it had none; the new look is the new image, or the fill. Marks follow the same rule, with the shape as the fallback.
- **A new look that draws nothing** (no image over a transparent fill, or a mark leaving the state that shows it, such as unchecking a checkbox) fades the old look out instead, at one minus the progress. A mark that shows only in some states (a checkbox's or radio's tick or dot, a menu item's check) never draws its shape in a transition where neither end shows it: checking a box whose `:checked` state alone has a mark image fades the image in over nothing, and unchecking fades it out.
- The outgoing image holds the frame it showed when the transition began.
- `image-rendering`, `skin-fit` and `focus-ring-skin` snap at the middle.

**The translucency caveat.** The rule is exact for opaque art. Where the new image is translucent, the old one shows through it until the transition ends, and then disappears at once. Keep per-state art opaque where it overlaps, or set no transition on that part. (A skin to no-skin transition over a transparent background is the exception above: the old skin fades out.)

## 7. Code skins

`Widget::setSkin` sets a skin for one part in one set of states, on one widget, on top of the theme:

```cpp
// The widget itself, every state: a named texture, sampled nearest.
play.setSkin(wb::PartSkin{.skin = wb::NineSlice{.slice = wb::Insets::all(4), .name = ctx.textureName("ui/panel")},
                          .imageFilter = wb::TextureFilter::Nearest});
// Hovered only: a gold tint over whatever image applies.
play.setSkin("", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{255, 220, 120, 255}});
// A slider's thumb when pressed, with a glow (section 12).
volume.setSkin("thumb", wb::WidgetState::Pressed, wb::PartSkin{.skin = knobPressed,
    .effects = wb::Effects{.spread = wb::SpreadEffect{.color = {255, 200, 80, 255}, .radius = 6}}});
volume.setSkin("thumb", wb::WidgetState::Pressed, std::nullopt);   // removes that entry
volume.clearSkins();                                  // removes every entry
```

- `PartSkin` has optional `skin`, `mark`, `focusRingSkin`, `skinTint`, `markTint`, `imageFilter`, `skinFit` and `effects`, and the flags `clearSkin`, `clearMark` and `clearFocusRingSkin` (which win over a value in the same entry). Each set field applies like the theme property of the same name; `effects` sets the part's whole `Style::effects`.
- **Precedence.** Entries apply after every theme rule, so they win over the theme. An entry matches when `state().hasAll(states)`. Among themselves they apply in order of how many states they name, ties in the order first set (replacing an entry keeps its place). So `setSkin("", wb::WidgetState::Hovered | wb::WidgetState::Pressed, ...)` beats `setSkin("", wb::WidgetState::Hovered, ...)` while both match.
- A theme hot reload keeps code skins on top.
- **No snap.** A change re-resolves at once without starting a transition: the widget's styles are resolved again in the state they were last resolved in, and a running state transition heads for the new target instead of snapping. A change repaints and never relayouts.
- Called from a state signal handler (`focused`, say), `setSkin` leaves that state change to the next update, which transitions and starts its triggers as usual.
- Setting an entry allocates (the widget's skin list); applying one never does.
- `Widget::setStylePatch(part, states, StylePatch)` is the same idea for every style field (colours, padding, font, effects as well as images). Its entries apply after the code skins, so they win over both the theme and `setSkin` ([theming guide](theming.md), section 2).

## 8. Animated skins

`SkinFrames` turns an image into a flipbook laid out on a sheet:

```cpp
struct SkinFrames { std::uint16_t count = 1, columns = 0, gap = 0; float fps = 12; bool loop = true; };
```

Frame `i` is the image's region moved by `(i % columns) * (region.w + gap)` and `(i / columns) * (region.h + gap)`; `columns == 0` means one row. In a theme file:

```wbtheme
Button.flame { skin: frames(texture("ui/flame", 0, 0, 8, 8), 8, 10, 4, loop) }   // 8 frames, 10 fps, 4 per row
Button.burst:pressed { skin: frames(image("burst.png", 0, 0, 32, 32), 6, 24, once) }
```

- **The frame clock.** Each part's skin, mark and ring image has a clock: the `Context::time()` at which it became the resolved image (a state change, `setSkin`, a theme change or the first resolve). The frame is `floor(elapsed * fps)`, computed from elapsed time (never accumulated), wrapping when looping and holding the last frame of a one-shot. The same image across a state change keeps its clock; a changed image (changed frames included) restarts it, so re-entering a state restarts its one-shot.
- **Self-resolved parts share the widget's part clock.** A `TabBar`'s tabs, a `Calendar`'s days, a `TimeField`'s segments and a `Splitter`'s handles resolve their per-tab and per-handle styles themselves, but their images take their flipbook clock from the widget's own clock for that part, not from each tab's or handle's state. So a one-shot on a per-tab state (`TabBar::tab:hover`) may already show as finished when that tab enters the state, and looping sheets on different tabs share one phase.
- **Outside a Context the clock starts at 0.** A skin resolved while the widget is not in a `Context` (`style()` before it is added) stamps its clock at time 0. Once the widget is added, the image keeps that clock, so its elapsed time is the whole `Context::time()`, not the time since it was added: a one-shot may show as finished at once.
- **Skins run on `Context::time()`, not the Animator's time scale.** A paused game (`Animator` time scale 0) still animates its menus.
- **The redraw rule.** A widget requests a redraw only when a frame it drew changes: painting records the time of the next frame change of every image drawn, and each update requests a redraw only once that time is reached. A finished one-shot, a single frame and a held frame request nothing. The tick stops when the widget's window painted a frame without painting the widget (scrolled out, culled) and starts again when it is painted. `Context::timeUntilNextTimer()` includes the next frame change, so an idle app sleeps until then.
- **Animatable values.** `AnimProperty::SkinTint` animates the widget's own `skinTint` (theme keyframe `skin-tint`, builder `.skinTint(from, to)`), and `AnimProperty::SkinFrame` its own skin's frame (keyframe `skin-frame`, builder `.skinFrame(from, to)`; floored and clamped to the sheet). A `SkinFrame` value replaces the clock's frame and stops the clock's redraws, so a HUD can scrub a sheet by value. Both replace their field (absolute), outlive the skin they were written on (a skin set later shows them), and `clearAnimatedStyle()` drops them ([animation guide](animation.md), section 7).

## 9. Texture names and the resolver

A skin can name its image (`NineSlice::name`, or `texture("name")` in a theme file) instead of holding a `TextureId`. The host's resolver maps names to textures:

```cpp
using TextureResolver = std::function<std::optional<wb::TextureRef>(std::string_view name)>;
struct TextureRef { TextureId texture; Size textureSize; Rect region; float density = 1; };
```

The `Context` (UI thread only) interns names and keeps their bindings:

- `textureName(name)` interns without resolving (a new name is pending); `resolveTextureName(name)` interns and calls the resolver now, returning whether it resolved; `lookupTexture(name)` is O(1) and null unless resolved; `textureNameText(name)` gives the text back. A `TextureName` is meaningful only in the Context that made it.
- `setTextureResolver(r)` marks every name pending; `refreshTextureNames()` and `refreshTextureName(name)` mark them again, for assets that streamed in or changed.

**Images by name.** An `Image` widget shows a named texture too, from the same resolver, and follows it:

```cpp
auto& portrait = panel.add<wb::Image>("portraits/scout");
portrait.setTextureName("portraits/medic");   // "" shows nothing
```

It measures as the texture's region over its density, and relayouts when that size changes. While the name does not resolve it draws nothing and measures as its padding. `textureName()` gives the name back, `setTexture` ends the following of it.

**When the resolver is called.** In `update()`, after posted jobs and timers and before styles, once per pending name; and in `resolveTextureName` (a `ThemeFile` calls it once per `texture()` name per parse, so a reload asks again). **Never** during paint, layout, `render()` or `prepareFrame()`, and never on another thread. So a resolver may touch the host's asset system freely, on the UI thread.

- A changed binding requests a redraw; only an `Image` that shows the name relayouts, when its size changes. Until a pending name resolves again, it keeps its previous binding.
- The result is sanitised: an invalid id or a non-positive size counts as unresolved, the region is clamped to the texture, and a density that is not positive and finite becomes 1.
- `textureNameUnresolved` is emitted once per failed resolution inside `update()`.
- **No resolver:** `update()` leaves pending names unbound, silently. A `ThemeFile` parsed with no resolver gives the Warning `unknown texture '<name>'` for each `texture()` and **keeps the skin**, which draws once a resolver is set (`setTextureResolver` marks every name pending), with no theme reload. Set the resolver before loading the theme to avoid the warnings.

**Lifetime.**

- The Context keeps the resolver until it is replaced or the Context is destroyed. Its captures must outlive that, or call `setTextureResolver({})` first.
- The textures it returns are the host's; the Context never destroys them. `destroyTexture(id)` sends every name bound to `id` back to pending, so it resolves again before the next paint.
- `resume()` after `deviceLost()` makes every name pending (hosts re-register externals under new ids).

**Re-entrancy and throws.** The resolver may create or destroy textures and register externals. It must not call `update()` or destroy the Context; a `setTextureResolver`, `resolveTextureName` or refresh call made from inside it does nothing (`resolveTextureName` returns `{Invalid, false}`). A throw propagates out of `update()` (or `resolveTextureName`); that name stays unbound until a refresh, and the other pending names resolve in the next update. Inside a `ThemeFile` parse a throw is the Error `texture resolver threw: <what()>`, and the theme is not applied.

## 10. Engine images as skins

External textures are skins like any other. Register the engine's image and use the id in a `NineSlice`, a `PartSkin` or a `TextureRef`:

- **SDL3:** `renderer->registerExternal(ctx, texture, width, height)` and `renderer->setExternalTexture(id, texture)` ([embedding guide](embedding-sdl3.md), section 7).
- **Vulkan:** `renderer->registerExternal(ctx, view, layout, width, height)` and `renderer->setExternalTexture(id, view, layout)` ([Vulkan guide](vulkan.md), section 8).

Returning the id from the resolver is how a theme names an engine image: `skin: texture("engine/minimap")`. Rebinding the id to another image (`setExternalTexture`) shows in the next frame; returning a different id after `refreshTextureName` does too, without relayout. After device loss the host re-registers its externals under new ids, and `ctx.resume()` re-resolves every name, so the skins follow (the GPU test "a skin bound to an external survives device loss through the resolver"). A layer that samples an external texture is never cached, because the host can change the image without telling WidgetBox ([effects guide](effects.md), section 8).

## 11. Crispness

- **Densities.** Give art at the density it is drawn at: a 2x asset has `density = 2` (`image("btn@2x.png", 2x)`, or `TextureRef::density`). Opaque art drawn at its own density is texel-exact on both renderers (the GPU tests "a skin at its own density is texel-exact"); nine-slice grid lines snap to whole pixels.
- **`image-set`.** `image-set(image("a.png", 1x), image("a@2x.png", 2x), image("a@3x.png", 3x))` loads only the entry with the smallest density at or above the theme's scale (`Context::largestWindowScale()` for a `ThemeFile`), else the largest. Regions and slices are written in 1x units, so each entry picks the same art.
- **SVG at scale.** A `ThemeFile` rasterises SVG images at `Context::largestWindowScale()` (the largest `dpiScale * userScale` over the windows) with that density, so they draw texel-exact there. When the scale changes (`Context::windowScalesChanged`, emitted inside `update()` before styles), a theme that used an SVG or an `image-set` is parsed again, as a reload, in the same update: it re-reads its files inside `update()`, and if decoding fails at the larger scale it keeps the previous theme. A host `ThemeFileOptions::imageLoader` gets that scale as `ImageRequest::svgScale` and reports each image's density in its `LoadedImage`.
- **The inset rule.** A nine-slice cell edge on the region's outer border that lies inside the texture (an atlas or sheet neighbour) is inset by half a texel when that cell is scaled, so with bilinear filtering no sample reaches the neighbour at any magnification, or at minification up to 2x, rotations included. Edges on the texture's own border are never inset, and a 1:1 cell keeps exact uvs. So atlas entries and sheet frames need **no padding or extruded borders** (the GPU tests "an atlas neighbour never bleeds into a scaled skin"); only art minified more than 2x (use `image-set` for that) still wants a gap.
- **`pixelated`** for pixel art: nearest sampling, exact at whole-number scales.
- **Parity.** Skins are content: both renderers match within 1 per channel per pixel at scales 1, 1.5, 2 and 3 (`tests/vulkan/gpu/test_vk_skin_parity.cpp`, which also compares the reference skin screen of section 13 at two times).

## 12. Part effects

A part's resolved `Style::effects` apply to that part's drawing, with layers ([effects guide](effects.md)): `Slider::thumb { glow: #FFC850 6 }` glows the thumb only, and `Slider::thumb { shader: wobble }` attaches the custom shader registered as `wobble` to the thumb's skin. They come from part rules in a theme or from `PartSkin::effects`.

- The layer, cache and degrade rules are the widget's. A part's time-driven effects tick the widget as its own do.
- `Widget::inkBounds()` grows by the largest reach among the parts' effects (conservative: the parts' rects are not known there).
- Part effects are not animatable by tracks (tracks target widgets); state transitions lerp them.
- **Known limit: one layer key per part.** Repeated boxes of one part (a ScrollArea's two thumbs, a TabBar's tabs, a Splitter's handles, a TextEdit's selection rects, a table header's sections) share one layer key, so with part effects only the first box is cached; the others render their layer every frame. Correct output, more passes.

## 13. Performance budget

Counted, never timed, on the **reference skin screen** (`tests/alloc/skin_screen.hpp`): 25 widgets, 4 checkboxes and 4 radios with image marks, 2 sliders with skinned track, fill and thumb, 2 progress bars with revealed fills, 2 scroll areas with thumb and track skins, 2 dropdowns with arrow marks, 4 buttons with per-state skins cross-fading on a hover toggle every 10 frames, 2 looping flipbook buttons and 1 one-shot, 1 named-texture skin and 1 focused button with a ring skin. Over 120 measured frames:

- **No allocation** in paint (cross-fades and flipbooks included), name lookups, the skin tick, plan, render, prepare and draw, on the core, the SDL3 renderer and the Vulkan renderer (the allocation tests). Only growth allocates: a new name, a new code skin, a part's first layer.
- **No layout pass**: skins never change layout.
- **Nothing created mid-frame**: no texture, sampler or pipeline (`Stats::samplersCreated` and `pipelinesCreated` on both renderers). The nearest sampler is created with the linear one; textures are created only in host calls, in the resolver (inside `update()`) and in theme parses.
- **One redraw per flipbook frame change** when nothing else animates, and none for a held, finished or culled one.
- A cached layer re-renders only when a texture it samples changes, or a flipbook inside it changes frame (per-texture generations, [effects guide](effects.md), section 8).

## 14. Phones

The Android smoke apps parse an in-memory theme that gives a checkbox a `texture("probe/tick")` mark over a looping 4-frame `frames(...)` skin, through an app-side resolver over generated textures, and read back the pixel at the tick's centre: `WB_SMOKE skin-mark ok` (the SDL3 app) and `WB_VK skin-mark ok` (the Vulkan app) when it matches the tick's texel within 2. The iOS build compiles, and Metal at runtime stays a manual check ([mobile guide](mobile.md), section 10).

## 15. Not supported

Known limitations: flipbooks made of separate files (a sprite sheet covers them); tiled nine-slice edges; mipmaps (`image-set` and SVG at scale cover minification); a `ThemeFile` atlas of all theme images; a separate radio mark for `MenuItem::check`; custom vertex shaders.
