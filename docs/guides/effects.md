# Effects and layers

WidgetBox draws a widget's subtree into an offscreen **layer** and composites it back with an effect: glow, outline, a drop shadow from the content's shape, tint, desaturate, dissolve, a shine sweep, the mesh deformations wobble, ripple and scale pulse, true group opacity, or your own fragment shader. A **backdrop blur** blurs what lies behind a widget, the host's 3D scene included. Everything here:

- is set from code (`Widget::setEffects`) or a theme file, and animates like any other style value;
- renders the same on `wb::sdl3` and `wb::vulkan` (section 9), and stays crisp at every scale (section 7);
- is reused while unchanged: a layer is rendered again only when its content changes (section 8);
- degrades to the plain content on a renderer or a frame that cannot draw it (section 6).

The types are in `<widgetbox/effects.hpp>` (in the `<widgetbox/widgetbox.hpp>` umbrella). The `widgetbox_effects_gallery` example shows every effect, a backdrop over a moving pattern and a custom shader, through `wb::App` on the SDL3 renderer or, with `--vulkan`, on `wb::vulkan`.

```cpp
#include <widgetbox/effects.hpp>

card.setEffects(wb::Effects{.spread = wb::SpreadEffect{.color = {120, 200, 255, 255}, .radius = 10}});
wb::animate(card).duration(1.5f).spreadRadius(4, 16).repeat(-1).yoyo();   // the glow breathes
```

## 1. Effects on a widget

A widget's effects are an `Effects` value with five optional **slots** and one flag. At most one effect of each slot applies:

| Slot | Type | Kinds |
|---|---|---|
| `spread` | `SpreadEffect` | `Glow`, `Outline`, `DropShadow` |
| `color` | `ColorEffect` | `Tint`, `Desaturate`, `Dissolve`, `Shine` |
| `deform` | `DeformEffect` | `Wobble`, `Ripple`, `ScalePulse` |
| `backdrop` | `BackdropBlur` | (one kind) |
| `shader` | `CustomShader` | your shader (section 4) |
| `isolate` | `bool` | a layer with no other effect: true group opacity |

- `Widget::setEffects(std::optional<Effects>)` sets a code override, which wins over the theme. `std::nullopt` returns to the theme's (`Style::effects`). A change repaints and never relayouts.
- `Widget::effects()` is the resolved value: the override, else the style's, with any animated values applied (section 3), always sanitised.
- Every slot but `backdrop`, and `isolate`, draws the widget through a layer: its own painting, its children and `paintOverChildren` go into the layer, then the layer is composited where the widget is. `backdrop` draws no layer of the widget: it blurs what is behind the widget's border box before the widget paints.
- **Units.** Lengths are logical pixels (layout units); the painter converts them to physical pixels with the window's scale. Angles are degrees.
- **Sanitising** (`wb::detail::sanitize`). A non-finite value becomes the field's default. Radii clamp to [0, 64], amounts to [0, 1], `strength` to [0, 4], and grids to [1, 64] cells per axis. So an elastic easing that overshoots, a NaN from a host, or a 10 000-cell grid never reaches a renderer.
- **Ink.** `Widget::inkBounds()` grows by what an effect draws past the widget: a spread's reach (`radius * 3 + |offset|` for Glow and DropShadow, whose blur sigma is `radius / 2`; `radius` for Outline) and a deform's (`amplitude`, or for ScalePulse `(half-diagonal + spread reach) * amplitude / 100`). So clipping and culling see the whole effect.
- **Input follows the undeformed widget.** Render transforms move hit-testing (see the [animation guide](animation.md), section 2), but a mesh deformation does not: the wobbling button is hit where its undeformed, transformed rect is.
- **Time.** An effect that changes with time (`Effects::timeDriven()`: a deform or a shine whose `speed` is not 0, or any custom shader) ticks its widget while it is drawn: each `Context::update` requests a redraw. The tick stops when the widget is no longer drawn or no longer time-driven, or when an update finds it was not painted since the update before (scrolled out of a scroll view, or otherwise culled by a clip), and starts again when it is painted. `t` below is `Context::time()` at paint.

### Spread effects (`SpreadEffect`)

Drawn under the content, from the content's alpha. Fields: `kind`, `color` (default white), `radius` (8), `offset` (0, 0), `strength` (1).

| Kind | What it draws |
|---|---|
| `Glow` | The alpha blurred by `radius` (a Gaussian, sigma `radius / 2`), tinted with `color`. |
| `Outline` | The alpha dilated by `radius` (a disc with an antialiased edge), in `color`: a band `radius` wide around the shape. Up to 8 px it is one pass; a wider outline is `ceil((radius + 1) / 8)` passes (at most 9 at 64 px), each searching 8 px (289 texels per pixel). The passes match one pass exactly for opaque content; on antialiased edges at large radii the outline's rim can differ by about 0.2 alpha. |
| `DropShadow` | The blurred alpha shifted by `offset`, in `color`. |

`strength` multiplies the spread's alpha. The layer is padded by the spread's reach, so the spread is never cut at the widget's edge (it is still clipped by the parent's clip).

### Colour effects (`ColorEffect`)

Fields: `kind`, `color` (white), `amount` (1), `angle` (30), `width` (24), `speed` (1), `seed` (0).

| Kind | What it does |
|---|---|
| `Tint` | Mixes RGB toward `color` by `amount`. |
| `Desaturate` | Mixes toward luma by `amount`. |
| `Dissolve` | Removes the 8 px cells where `hashNoise(px / 8, seed) < amount`, and draws `color` within 2 px of a removed cell's edge. Cells and edge are logical pixels, so the pattern does not change with DPI. The spread dissolves with the content: a removed cell loses its glow too. |
| `Shine` | A band `width` wide, at `angle` degrees, crossing the widget once every `1 / speed` seconds, adding `color * color.a` where the content has alpha. `speed` 0 holds the band at `amount` (0 to 1 across). |

Dissolve's cells and Shine's band are laid out over the widget's unclipped frame (`LayerFx::frame`: its bounds in pixels, padded by the spread's reach), not over the layer's clipped texture. A widget scrolled half out of a scroll view, or sliding in from past the window's edge, keeps its pattern where it was on the widget.

`detail::hashNoise(x, y, seed)` is a 32-bit PCG hash, the same bits in C++ and GLSL.

### Deformations (`DeformEffect`)

The composite is drawn as a `gridX x gridY` mesh (default 16 x 16, at most 64 per axis) whose vertices are displaced on the CPU at paint. Fields: `kind`, `amplitude` (4), `frequency` (1.5), `speed` (1), `phase` (0, in cycles), `gridX`, `gridY`. `u` and `v` run 0 to 1 over the widget's unclipped frame (as Dissolve's cells do), so a clip that cuts the layer does not move the wave; the mesh covers the visible part of the layer.

| Kind | Displacement of each vertex |
|---|---|
| `Wobble` | `amplitude * (sin(2 pi (f v + s t + phase)), cos(2 pi (f u + s t + phase)))` |
| `Ripple` | `amplitude * sin(2 pi (f r / R - s t + phase))` along the radius from the centre (`R` is the half-diagonal) |
| `ScalePulse` | a uniform scale about the centre by `1 + amplitude / 100 * sin(2 pi (s t + phase))` (`amplitude` in percent) |

A deform moves the composite only: its content is not rendered again while it moves (section 8). A deformed composite samples the layer with linear filtering; an undeformed one samples texel centres.

### Backdrop blur (`BackdropBlur`)

Fields: `radius` (12), `tint` (transparent), `cornerRadius` (-1: the style's radius). It blurs what is behind the widget's border box by `radius`, clips it to the rounded rect, then draws `tint` over it (source-over). The widget's own background and children paint on top. What "behind" holds is section 5.

### Isolate

`isolate = true` draws the subtree through a layer with no effect. The widget's opacity (and every ancestor's) then applies once, to the composite: overlapping translucent children no longer show through each other, as they do under plain `setOpacity`.

## 2. Effects in theme files

Each effect is a rule property (the theme grammar is in the [theming guide](theming.md), section 6). Lengths are unitless numbers in logical pixels, angles unitless degrees, colours the usual value grammar (`#hex`, names, `$tokens`, `mix()`, `alpha()`). An *amount* is a number or a percent (`40%` is 0.4). Values are sanitised as in section 1.

| Property | Syntax | Slot and fields |
|---|---|---|
| `glow` | `glow: <color> <radius> [<strength>]` | spread: Glow, `color`, `radius`, `strength` (default 1) |
| `outline` | `outline: <color> <width>` | spread: Outline, `color`, `radius` = width |
| `shadow-shape` | `shadow-shape: <color> <radius> <dx> <dy>` | spread: DropShadow, `color`, `radius`, `offset` (`shadow` is the box shadow) |
| `tint` | `tint: <color> <amount>` | color: Tint |
| `desaturate` | `desaturate: <amount>` | color: Desaturate |
| `dissolve` | `dissolve: <amount> <edge-color> [<seed>]` | color: Dissolve; `seed` a whole number (default 0), read through a float: exact up to 16777216 (2^24); larger values round to a nearby float, and 4294967295 itself is rejected |
| `shine` | `shine: <color> <angle> <width> <speed>` | color: Shine (`amount` stays 1) |
| `wobble` | `wobble: <amplitude> <frequency> <speed> [<gridX> <gridY>]` | deform: Wobble; grids whole numbers 1 to 64 (default 16) |
| `ripple` | `ripple: <amplitude> <frequency> <speed>` | deform: Ripple |
| `pulse` | `pulse: <percent> <speed>` | deform: ScalePulse; `5` and `5%` both mean 5 percent |
| `backdrop-blur` | `backdrop-blur: <radius> [<tint>]` | backdrop: `radius`, `tint` (default transparent), `cornerRadius` -1 |
| `shader` | `shader: <name> [<p0> ... <p15>]` | shader: the id registered under `<name>` (an identifier or a string), up to 16 params |
| `isolate` | `isolate: true \| false \| none` | `isolate` (`none` is false) |
| `effects` | `effects: none` | clears every slot and `isolate` |

```wbtheme
Button.primary        { glow: $primary 6; }
Button.primary:hover  { glow: $primary 10 1.5; shine: alpha(white, 60%) 30 24 0.8 }
Panel.glass           { backdrop-blur: 12 alpha(black, 20%); radius: 14 }
Panel.boss            { shader: "crackle" 1 0.5 0.2 1; wobble: 2 1.5 0.6 }
Panel.boss:disabled   { effects: none; desaturate: 100% }
Label.plain           { glow: none }
```

- **`none`** on any slot property removes that slot, even when a less specific rule set it (`StylePatch::clearSpread`, `clearColorEffect`, `clearDeform`, `clearBackdrop`, `clearShader`). `effects: none` clears them all (`clearEffects`) and also drops the effect values set earlier in the same rule.
- **One property per slot per rule.** `glow`, `outline` and `shadow-shape` share the spread slot; `tint`, `desaturate`, `dissolve` and `shine` the colour slot; `wobble`, `ripple` and `pulse` the deform slot. A second one in one rule (`none` included) wins and gives the Warning `effect slot <spread|color|deform|backdrop|shader> set twice` at the later property. Two rules setting one slot is the cascade, with no diagnostic.
- **Shader names.** `shader:` resolves the name through `Context::shaderByName` when the theme is **parsed** (`ThemeFile` passes it as `ThemeParseOptions::resolveShader`). Register the shader and its name (`ctx.registerShaderName("crackle", id)`) before loading the theme: a name registered after the theme was parsed takes effect only when the theme is parsed again (a hot reload, or loading it again). An unknown name is the Warning `unknown shader '<name>'` at the name, and that declaration is ignored (the rest of the rule applies). More than 16 parameters is an Error.
- Malformed values are Errors, as for every property. Hot reload applies effects like every other property.

### Effects on parts

A part rule's effects apply to that part's drawing alone, through the same layers. So a skin part can glow, wobble or run your shader while the rest of its widget does not:

```wbtheme
Slider::thumb             { skin: texture("ui/knob"); glow: $primary 6 }
Slider::thumb:pressed     { glow: $primary 10 1.5 }
Toast::accent             { shine: alpha(white, 60%) 30 12 0.8 }
Checkbox::indicator       { shader: "crackle" 1 0.5 0.2 1 }
```

- In code, `PartSkin::effects` sets a part's whole `Style::effects` (`widget.setSkin("thumb", wb::WidgetState::Pressed, wb::PartSkin{.effects = ...})`, the [skinning guide](skinning.md), section 7).
- A part's layer covers the part's box (its skin, fill and mark) and is keyed by the widget's `serial()` with the part's slot in the top byte. A part backdrop blurs behind the part's box, with the part's `radius` as its corner unless `cornerRadius` is set.
- The layer, cache, degrade and crispness rules are the widget's (sections 6 to 8). A part's time-driven effects tick the widget like its own.
- `Widget::inkBounds()` grows by the largest reach among the parts' effects: conservative, since the parts' rects are not known there.
- Part effects are not animatable by tracks (tracks target widgets, section 3); a state transition lerps them like the widget's.
- **Known limit:** repeated boxes of one part (a ScrollArea's two thumbs, a TabBar's tabs, a Splitter's handles, a TextEdit's selection rects, a table header's sections) share one layer key, so with part effects only the first box is cached and the others render their layer every frame.

## 3. Animating effect values

Eight animatable properties drive effect fields (`AnimProperty` 13 to 20). In code:

```cpp
wb::animate(tile).duration(2).effectAmount(0, 1).repeat(-1).yoyo();     // the colour slot's amount
wb::animate(tile).spreadRadius(4, 16);                                  // the spread's radius
wb::animate(tile).deformAmplitude(0, 6);
wb::animate(tile).shaderParam(1, 0.2f, 1);                              // CustomShader::params[1]
wb::animate(tile).color(wb::AnimProperty::EffectColor, {255, 0, 0, 255}, {0, 0, 255, 255});
```

The others go through `.keys(AnimProperty::SpreadStrength, keys)` and the like. In `@animation` blocks:

| Keyframe property | `AnimProperty` | Field | Value |
|---|---|---|---|
| `effect-amount` | `EffectAmount` (13) | the colour slot's `amount` | number or percent |
| `spread-radius` | `SpreadRadius` (14) | the spread's `radius` | number |
| `spread-strength` | `SpreadStrength` (15) | the spread's `strength` | number |
| `deform-amplitude` | `DeformAmplitude` (16) | the deform's `amplitude` | number |
| `deform-phase` | `DeformPhase` (17) | the deform's `phase` | number (cycles) |
| `backdrop-radius` | `BackdropRadius` (18) | the backdrop's `radius` | number |
| `shader-param-<n>` | `ShaderParam` (19), `custom` "n" | `CustomShader::params[n]`, n 0 to 15 | number |
| `effect-color` | `EffectColor` (20) | the colour slot's `color` | an absolute colour |

```wbtheme
@animation dissolve-out { duration: 0.6; ease: in-quad; from { effect-amount: 0 } to { effect-amount: 100% } }
Panel.enemy { dissolve: 0 #ff8000 7; on-disappear: dissolve-out }
```

The rules:

- **An animated value replaces its field.** It is absolute, like a `background` or `radius` track: `effectAmount(0, 1)` runs a dissolve from 0 to 1 whatever amount the theme set. It is not an offset over the resolved value.
- **It applies only to a slot that is set**, by the style or the override. On a widget without that slot it does nothing (an `EffectAmount` track on a widget with no colour effect draws no layer).
- **A held value outlives its slot.** The value is kept on the widget, not in the slot, until `clearAnimatedStyle()` or a `revert` fill. It applies across kinds: an `EffectAmount` held from a Tint applies to a Dissolve when a state rule switches the colour slot's kind, and it comes back when the slot is set again after a rule cleared it. Background and radius tracks behave the same way.
- Values are sanitised (an elastic overshoot stays in range). They repaint and never relayout. A layer's content stays cached while they change: amounts, colours, spread values, deform values and shader params all apply at the composite.
- `ShaderParam` takes its index from `AnimationTrack::custom`, exactly "0" to "15". Any other text (`"16"`, `"01"`, `" 1"`) drops the track when it starts; `shader-param-16` in a theme is the Warning `unknown animation property 'shader-param-16' (shader-param-<n> takes n from 0 to 15)`. Each index has its own "newest wins" owner, so two animations on params 0 and 1 run together.

## 4. Custom shaders

A custom shader replaces a layer's composite with your own fragment shader. WidgetBox passes it a fixed set of inputs (ABI version 1, `wb::detail::kCustomShaderAbi`); you compile it yourself and register it with each renderer.

**Write it** in GLSL 450 against the installed include `<widgetbox/shaders/custom_effect.glsl>` (in `include/` of the source tree and of an install), whose header comment is the reference:

```glsl
#version 450
#extension GL_GOOGLE_include_directive : require
#include <widgetbox/shaders/custom_effect.glsl>

void main() {
    vec4 c = texture(wbLayer, uv) * wb.params[0] * texture(wbTexture0, uv);   // premultiplied, sRGB-encoded
    outColor = wbOutput(c) * color.a;
}
```

This is equivalent to `tests/shaders/custom_tint.frag`, the shader the tests and the gallery register.

**Compile it** with the include directory, to the formats your renderers need (the commands `tools/compile_shaders.cmake` runs for the built-in shaders, with the same pinned glslang, SPIRV-Cross and DXC):

```sh
glslang -V --target-env vulkan1.0 -I<prefix>/include my.frag -o my.frag.spv           # SPIR-V
spirv-cross my.frag.spv --msl --msl-decoration-binding --output my.frag.msl             # MSL, entry main0
spirv-cross my.frag.spv --hlsl --shader-model 60 --output my.frag.hlsl
dxc -T ps_6_0 -E main my.frag.hlsl -Fo my.frag.dxil                                     # DXIL
```

`wb::vulkan` takes SPIR-V. `wb::sdl3` takes whichever format its device uses: SPIR-V (Vulkan), DXIL (D3D12) or MSL (Metal).

**Register it** on each renderer, outside a frame:

```cpp
// SDL3: the bytes of each format you have; the device's own format must not be empty.
wb::sdl3::CustomShaderDesc desc{.spirv = spv, .msl = msl, .dxil = dxil};   // mslEntry defaults to "main0"
std::string error;
wb::ShaderId id = sdlRenderer.registerShader(desc, &error);

// Vulkan (render thread): the SPIR-V words. Under the same id on a second renderer:
vkRenderer.registerShaderAs(id, spirvWords, &error);

ctx.registerShaderName("crackle", id);          // for theme files (section 2)
widget.setEffects(wb::Effects{.shader = wb::CustomShader{.id = id, .params = {1, 0.5f, 0.2f, 1}}});
```

- Ids come from one process-wide counter (`detail::nextShaderId()`), so `registerShaderAs` can give a second renderer the same id and both draw the same `Effects::shader`.
- Registration builds every pipeline the shader needs at once: one for the offscreen layer format and one per target (format) the renderer has; a target added later gets its own with its built-in pipelines. No pipeline is created inside a frame (`Stats::pipelinesCreated`).
- **Failure** returns `ShaderId::Invalid` with the reason in `*error`: no bytes for the device's format, SPIR-V without a fragment entry point named `main` (wrong-stage bytecode is refused before any driver call), or a shader or pipeline the driver refuses (the message names the target). On SDL3, a DXIL or MSL error is SDL's (`SDL_GetError()` is in the message).
- **Unknown ids** (never registered on this renderer, released, or `Invalid`) composite the layer plainly, exactly as `isolate`.
- `releaseShader(id)` forgets the id at once (later frames composite plainly) and frees its GPU objects once the frames in flight that used it have completed.
- An owning SDL3 renderer and `wb::vulkan::Renderer::recreate` register their shaders again after a device loss; a borrowing SDL3 host registers them on its new renderer with `registerShaderAs`.
- `Stats::customShadersLive` counts the shaders registered now.

**What the shader replaces.** The layer's built-in composite: its spread and colour effects are not drawn (the spread passes still run, a known cost: leave the spread unset on a shader layer). A deform set alongside still displaces the mesh, which your shader shades. A backdrop never uses it. The vertex shader is WidgetBox's own `ui.vert`; custom vertex shaders are not supported.

### The ABI (version 1)

Inputs from `ui.vert`:

| Location | Name | Meaning |
|---|---|---|
| 0 | `uv` | 0 to 1 across the layer texture (on a deformed mesh, the undeformed grid's coordinates). Linear filtering at `uv` on an undeformed composite lands on texel centres, so the layer is reproduced exactly. |
| 1 | `color` | The vertex colour: white, its alpha the composite's opacity (straight alpha). The pipeline applies no opacity: multiply by `color.a`. |
| 2 | `wbPos` | The position in window pixels. |

Output `outColor` (location 0) is premultiplied colour in the target's output mode, blended `ONE, ONE_MINUS_SRC_ALPHA`. Pass your premultiplied, sRGB-encoded result through `wbOutput()` (the target may be `_SRGB`, which wants linear values, or float, linear times the SDR white scale; inside an enclosing layer it is encoded), then multiply by `color.a`.

Textures, set 2, linear filtering, clamp to edge:

| Binding | Name | Contents |
|---|---|---|
| 0 | `wbLayer` | The layer: premultiplied, sRGB-encoded colour, half floats. |
| 1 | `wbTexture0` | `CustomShader::textures[0]` as stored (RGBA8 premultiplied on upload; R8 in `.r`); white when `Invalid` or unknown. |
| 2 | `wbTexture1` | `CustomShader::textures[1]`, the same way. |

Uniforms: set 3, binding 0, std140, the block `wb`, which is `wb::detail::CustomUniforms` (176 bytes; its layout is pinned by tests on both sides):

| Offset | C++ (`CustomUniforms`) | GLSL (`wb.`) | Type | Meaning |
|---|---|---|---|---|
| 0 | `rect[4]` | `rect` | vec4 | The widget's unclipped frame x0, y0, x1, y1 in window pixels (`LayerFx::frame`: its bounds, padded by a spread's reach). Lay patterns out over it (`wbFramePx()`), so they stay with the widget while a clip cuts the layer. |
| 16 | `layerRect[4]` | `layerRect` | vec4 | The layer texture's rect x0, y0, x1, y1 in window pixels: the part of the padded widget inside the clip, which `uv` spans. Equal to `rect` when nothing clips the widget. |
| 32 | `time` | `time` | float | `Context::time()` at paint, in seconds. |
| 36 | `opacity` | `opacity` | float | The composite's opacity (already in `color.a`: informational). |
| 40 | `scale` | `scale` | float | The raster scale, physical pixels per logical pixel. |
| 44 | `state` | `state` | uint | The widget's state bits (0 in ABI 1). |
| 48 | `params[16]` | `params` | vec4[4] | `CustomShader::params`: `params[i]` is `wb.params[i / 4][i % 4]`, or `wbParam(i)`. |
| 112 | `version` | `version` | uint | 1. |
| 116 | `output` | `outputMode` | uint | The target's output: 0 Encoded, 1 Linear, 2 LinearScaled (`output` is reserved in GLSL). |
| 120 | `sdrWhiteScale` | `sdrWhiteScale` | float | LinearScaled's SDR white scale. |
| 124 | `pad` | `pad` | uint | Reserved, 0. |
| 128 | `pad2[12]` | `pad2` | vec4[3] | Reserved, 0. |

The include also defines `wbParam(i)`, `wbToLinear(rgb)`, `wbOutput(premultipliedEncoded)` and `wbFramePx()` (the fragment's pixel in the frame, from `rect`'s top-left). A later ABI version keeps these offsets and uses the reserved words.

## 5. The backdrop and the scene image

A backdrop's capture is what lies behind the widget, in window pixels:

1. it starts **transparent** (the host's clear colour is not WidgetBox content, and the two renderers could not agree on it otherwise);
2. then the host's **scene image**, if the window has one;
3. then every WidgetBox command drawn before the backdrop in the window, or in a layer enclosing it (finished layers' composites included).

It is blurred by `radius`, clipped to the widget's rounded rect, and tinted. A backdrop inside a layer works, and that layer is rendered again every frame (its hash cannot see what is behind it).

The scene image is your 3D scene, so a glass panel blurs the game:

- **SDL3:** `RenderTarget::sceneTexture`, a texture on the renderer's device with `SDL_GPU_TEXTUREUSAGE_SAMPLER`, the size of the target, sampled 1:1 in window pixels. If you render into it in the same command buffer, do so before `Context::render()`.
- **Vulkan:** `prepare(frame, cmd, slot, PrepareInfo{.scenes = scenes})`, with a `SceneImage {window, view, extent}` per window that has one: a view of the window's pixels from its origin, in `SHADER_READ_ONLY_OPTIMAL` when `prepare`'s commands run. See the [Vulkan guide](vulkan.md), section 3.
- **`wb::App`, an owning SDL3 renderer, or a Vulkan `Presenter`:** nothing to do. The scene of `setScene` is the scene image. It lies over opaque black, so there the capture starts opaque black, and an alpha below 1 in the scene does not show.
- In both, the image holds premultiplied, sRGB-encoded colour in a non-sRGB format, like an external texture. The values of a float image count as sRGB-encoded too: encode a scene that is in linear light first.

Without a scene image the capture holds only WidgetBox's content.

## 6. The degrade rule

Draw data describes layers without requiring them. A layer is content commands followed by an `Effect::Layer` composite; a backdrop is an `Effect::Backdrop` command. Drawing every command except those two kinds, in order, **is the plain content**. So a renderer that cannot draw an effect draws the widget as if it had none:

- a layer whose texture cannot be created (wider or taller than the device allows; the painter already clamps layers to the clip, the viewport and `kMaxLayerExtent`, 8192 px), draws its content plainly, and a backdrop that cannot be captured draws nothing;
- `wb::vulkan`: a `draw` of a frame the latest `prepare` (with that slot) did not record draws every layer plainly, since its offscreen images may have been re-rendered or reused. A host that skips `prepare` gets plain content, never stale pixels. Running out of descriptor sets degrades the same way;
- an unknown or released shader id composites plainly;
- past 16 383 open layers, or 49 151 layers and backdrops in one list, a layer draws its content straight into the enclosing one and a backdrop emits nothing;
- a backend that knows no layers (a custom `RendererBackend`) skips the two kinds and draws the rest as before.

Empty layers emit nothing at all: a zero-size widget, content that draws nothing, or a layer wholly clipped away gives no `DrawLayer`, no offscreen pass and no composite.

## 7. Layers and crispness

- **Layers are draw data.** `DrawList::layers` holds a `DrawLayer` per layer and backdrop: a stable `key` (the widget's `serial()`, never an address), a `contentHash`, its pixel `rect`, its `parent` and `depth`, and its `LayerFx` (lengths in pixels). Each `DrawCmd` names the layer its content belongs to (`layer`; 0 is the window). A layer's content commands are contiguous and come before its composite, which belongs to the parent layer; nested layers nest their ranges and are recorded deepest first. The full contract is in `draw.hpp` and `backend.hpp`.
- **Rendered at the size it is shown at.** Layer content is tessellated in window pixel space (render transforms are already applied per vertex), and the layer's texture is exactly the content's device bounds rounded out to whole pixels, intersected with the clip, padded by the spread. The composite samples it 1:1 at texel centres unless a deform moves it. Spreads pad the layer; they never shrink the content. Nothing is drawn into a low-resolution buffer and stretched.
- **Clipping.** The content is clipped exactly as without the layer, and the composite by the parent's clip. Effect patterns (a deform's wave, Dissolve's cells, Shine's band, a custom shader's `rect`) are anchored to the widget's unclipped frame, so clipping never moves them. Opacity in effect at the layer (the widget's own and its ancestors') applies once, to the composite; opacity pushed inside the layer bakes into its content.
- **16-bit float layers.** Layer and scratch textures are `R16G16B16A16_SFLOAT` holding premultiplied, sRGB-encoded colour, on both renderers. 8-bit layers would round stacked translucent content twice and miss the "within 1" bar; 16F also removes banding from blurs and glows. The cost is memory: 8 bytes per pixel, so a full 1920 x 1080 layer is about 16 MB. `wb::vulkan::Renderer::create` fails on a device that cannot blend into and linearly sample that format (it is mandatory in Vulkan); the SDL3 renderer requires it too.
- **Tolerances**, per channel, measured by the parity suite (`tests/vulkan/gpu/test_vk_effect_parity.cpp`, both renderers, both pass modes, `R8G8B8A8_UNORM` and `B8G8R8A8_UNORM`, scales 1, 1.5, 2 and 3, targets cleared to transparent so alpha is compared):

| Comparison | Bound | Measured on RADV | Measured on NVIDIA (informational) |
|---|---|---|---|
| A layer against the plain drawing, no overlapping translucent draws (text, edges and shapes over opaque fills) | 1 | 0 | 1 |
| A layer against the plain drawing, real-font text | 1 | 1 | 1 |
| Clipped and nested layers against the plain drawing | 1 | 1 | 1 |
| A layer against the plain drawing, translucent draws overlapping each other | 2 | 1 | 2 |
| Layers, `wb::sdl3` against `wb::vulkan` | 1 | 0 | 0 |
| Colour effects and deforms, `wb::sdl3` against `wb::vulkan` | 2 | 0 | 0 |
| Spreads and backdrops, `wb::sdl3` against `wb::vulkan` | 4 | 0 | 0 |
| The reference effect screen (section 10), `wb::sdl3` against `wb::vulkan` | 4 | 0 | 0 |

Why overlapping translucency gets 2: the plain drawing rounds every blend to 8 bits in the target, while a layer rounds once when it is composited, so where translucent draws overlap the two can differ by 2 on drivers that round blends as NVIDIA's do. No layer format can match within 1 there. Where nothing translucent overlaps (the crispness bar: text and edges over opaque fills) the bound is 1, and opaque pixels match exactly. Renderer parity is 0 here because both renderers run the same SPIR-V on the same device; the bounds leave room for other drivers and for Metal and D3D12 through SDL_GPU.

## 8. Reuse and caching

- Each renderer keeps a layer cache per (window, key): the texture, the content hash, the size and the layer's **texture key**. A layer whose hash, size and texture key match is drawn from its cached texture with no pass (`Stats::layerCacheHits`). The hash is rebased to the layer's origin, so a whole-pixel move keeps it.
- **Per-texture generations** (`wb::detail::TextureGenerations` in `detail/effect_plan.hpp`). Each renderer keeps a generation per texture id: creating, updating or binding an id bumps it, and destroying one forgets it (its generation becomes 0; generations come from one sequence, so an id created again never repeats a generation a cached key was made with). A layer's texture key (`layerTextureKeys`) hashes the id and generation of every texture its content samples, nested layers and custom-shader bindings included. So a cached layer renders again only when a texture **it samples** changes: a new glyph-atlas page, a skin's texture replaced, or a flipbook inside the layer moving to another frame (a frame change changes the content hash). No context-wide counter invalidates every layer.
- Spread results are cached with their layer: the blur or dilate passes run only when the content pass runs or the spread's kind or radius changed. A static glow does not blur every frame; an animated radius does.
- Never cached: a layer containing a backdrop (its hash cannot see what is behind it), and a layer that samples an external texture (the host can change it without telling WidgetBox; its texture key is `kUncacheableTextures`). Backdrop captures run every frame.
- Colour amounts, shine, deforms, opacity and shader params apply at the composite, so animating them renders no layer content again.
- Offscreen textures come from a pool keyed by size. An entry unused for 120 frames is released. A pool miss inside a frame is allowed (growth) and counts in `Stats::layerTexturesCreated`; `layerTexturesLive` counts the live ones. The SDL3 renderer creates them in `prepareFrame`, before the host's command buffer is open.
- Counters on both renderers' `Stats`: `layerPasses`, `layerCacheHits`, `blurPasses` (blur and dilate passes), `backdropCaptures`, `layerTexturesCreated`, `layerTexturesLive`, `customShadersLive`.

## 9. The two renderers

- **SDL3** records the offscreen passes inside `render()`, before each window's pass, as separate render passes on the same command buffer, in both the owning and the borrowing mode. Pipelines for the layer format and each target format are created with the renderer, at `setTarget`, `claimWindow` and device re-creation, and for custom shaders at `registerShader`.
- **Vulkan** records them in `prepare`, outside the host's pass, and the composites in `draw` and `renderToImage`. Its passes use the renderer's own render pass and framebuffers (or dynamic rendering), and its pool images use dedicated memory. Section 3 of the [Vulkan guide](vulkan.md) has the frame, `PrepareInfo` and the skipped-prepare rule.
- Both run the same committed shaders (`ui.vert`, `layer.frag`, `blur.frag`) and the same GPU-free planner (`wb::detail::planEffects`), so parity is structural. The parity suite in section 7 checks it.

## 10. Performance budget

Counted, never timed, on a reference effect screen of 12 widgets, all animating: 4 with glow, 2 with shine, 2 with wobble, 1 with a backdrop, 1 with dissolve and 2 isolated (`buildEffectScreen` in the tests, and the gallery has the same mix and more):

- When nothing changes but time-driven parameters, a frame renders 0 `layerPasses` beyond the time-driven ones: a wobble or a shine animates its composite only.
- Offscreen passes per frame are at most `layers + 2 * blurred spreads + outline passes + 3 * backdrops`, where a glow or drop shadow is 2 passes and an outline `radius` px wide is 1 pass up to 8 px and `ceil((radius + 1) / 8)` beyond (at most 9). No pass reads more than 289 texels per pixel for a dilate, or 97 for a blur.
- **Texture changes re-render only the layers that sample them** (per-texture generations, section 8). A texture created, updated, destroyed or bound by the host renders again the cached layers whose content samples it, and no others: text input that uploads a new glyph-atlas page re-renders the layers that draw text from that page, and a host that rebinds an external image every frame affects only layers that sample it (which are never cached anyway). Computing the keys allocates nothing per frame.
- A steady-state frame allocates nothing on either renderer (paint, plan, render, prepare and draw; the allocation tests). Growth (a new layer key, a bigger layer, a new shader) may allocate.
- No pipeline, shader module, render pass, descriptor set layout or sampler is created inside a frame: only at renderer creation, `addTarget`, `recreate` and `registerShader`, and on SDL3 at `setTarget`, `claimWindow` and device re-creation for a new target format (`Stats::pipelinesCreated`).

The gallery's Vulkan smoke run shows the budget at work: over 120 frames of 13 animated effects it reports about 1400 cache hits and only 20 to 50 layer passes in a run of up to about two seconds (`wb::App` steps real time, so a longer run makes more). The first frame renders every layer, and after it only the glow renders its content again, because its animated radius changes the padded size of its layer. Shine, wobble, ripple, pulse, the tint and dissolve amounts, the isolated tile's opacity and the shader parameter animate the composite alone.

## 11. Phones

The Android smoke apps each draw a glow and a wobble widget and read back a pixel inside the glow's halo on the device: `WB_SMOKE effect-glow ok` (the SDL3 app, drawing its window again offscreen on the app's GPU device) and `WB_VK effect-glow ok` (the Vulkan app, with `renderToImage`). The iOS build compiles the new shaders and the `macos` CI job compiles their `.msl` with `metal -c`; Metal at runtime stays a manual check per release ([mobile guide](mobile.md), section 10). DXIL is verified only by compilation.

## 12. Known limits

- Custom vertex shaders are not in ABI 1 (the version leaves room for them).
- Repeated boxes of one part share one layer key, so with part effects only the first is cached (section 2, "Effects on parts").
- `CustomUniforms::state` is 0 in ABI 1.
- A shader layer with a spread still runs the spread passes.
