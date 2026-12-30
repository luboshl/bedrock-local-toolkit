# Bedrock Menu Studio · Technical guide

[User guide](README.md) · [Manifest](manifest.json) · [Generator](code.js) · [Panel](panel.html)

## Architecture

Menu Studio is a local Figma Design development plugin. The manifest registers
`code.js` as the sandbox entry point and `assets.html` as the UI. Figma injects the
HTML through `__html__`. The plugin requests dynamic page access and allows no
network domains. The desktop app handles its own document storage. The plugin
does not run a server, call a REST API or modify the game.

| File | Responsibility |
| --- | --- |
| [design/colors.json](design/colors.json) | Named solid colors as six hexadecimal digits and opacity from 0 to 1 |
| [design/typography.json](design/typography.json) | Ordered family and face pairs, point sizes and Figma line heights |
| [design/effects.json](design/effects.json) | Named arrays of native shadows and blurs |
| [design/components.json](design/components.json) | Main component, variant sets, layers, property bindings, nested instances and state transitions |
| [design/screens.json](design/screens.json) | Three top-level frames, geometry, instance overrides and navigation |
| [design/paths.json](design/paths.json) | SVG path data for icons and the block title |
| [design/images.json](design/images.json) | Base64 lake, avatar and checker tile assets |
| [build.mjs](build.mjs) | Packs the seven sources and panel into the checked-in runtime HTML, checks freshness or splits an export |
| [code.js](code.js) | Validates the model, resolves document objects, draws layers and reads or updates live properties |
| [panel.html](panel.html) | Operation selector, source picker, target list and local download |

The original lake was reconstructed from a supplied mockup. The avatar derives
from the repository's `GameMod/menu-avatar.bmp`. No fonts are bundled.

### Build and distribution

Run the following commands from the repository root with a recent Node.js version
with the built-in test runner. No npm dependencies are needed.

```powershell
node figma/build.mjs
node figma/build.mjs --check
node --check figma/code.js
node --test figma/tests/studio.test.cjs figma/tests/panel.test.cjs
```

Rebuild after changing any design JSON or the panel. Edit the sources and
regenerate [assets.html](assets.html) together. The build escapes less-than signs
inside the JSON data block. The sandbox reads the first script block and the UI
reads the same block through its DOM ID. Editing `code.js` alone needs no build.
Distribute the whole folder, including both guides. The three runtime files are
`manifest.json`, `code.js` and `assets.html`. Preserve the manifest ID across
installations so the plugin retains access to its private node metadata.

To review a Figma export in version control, split it into a **new** directory.

```powershell
node figma/build.mjs --split .\bedrock-menu.json .\review-design
git diff --no-index -- figma/design/screens.json review-design/screens.json
```

The split command checks the version and section presence. It refuses to overwrite
an existing directory. Review the differences, copy the intended parts into
`figma/design/`, rebuild and run the tests. A diff may include normalized Figma
paint defaults, subpixel geometry and the font selected on the exporting computer.
The plugin has no access to the repository and does not commit changes.

## Model contract

A portable file contains `schemaVersion: 1` and seven objects named after the
source files. Every import and update expects the complete file, including images.
A panel selection is a separate list of strings such as `colors/Cyan`,
`components/Switch` or `screens/Home`. The UI accepts up to 16,000,000 bytes
for both input and output. Import and Update check `File.size` before reading.
Export checks `Blob.size` after UTF-8 encoding the formatted JSON with its
trailing newline. Each run revokes the prior download and clears the copy
field. Oversized exports leave both options hidden and allow a retry.

A representative instance in the right column of Home looks like this.

```json
{
  "slot": "zoom",
  "name": "Zoom",
  "type": "INSTANCE",
  "component": "Module row",
  "variant": "On",
  "properties": { "Label": "Zoom" },
  "links": { "Label": "Zoom settings", "Next": "Zoom settings" }
}
```

- A child `slot` is a stable identifier within its parent. Import and Update
  resolve version 1 `links` keys against the bundled variant. They use the
  corresponding child tag or the bundled child position for untagged instances.
  Text bindings use layer tags.
  Renaming a click layer or repeating a display name preserves its destination.
  The bundled hierarchy defines the supported slots, order, node types, component
  families and variant names. Structural changes require updating the bundled
  template and testing a migration for existing documents.
- A variant set declares its `property` and `variants`. A text layer's `bind`
  exposes a shared Figma text property. Instances use `properties` and `nested`
  for overrides. For example, a row can set `nested.Value.Value` to `29°` and
  `nested.Slider.Position` to `35%`. Figma's document-specific property ID
  suffixes are resolved at runtime. A direct instance supplies all text keys
  bound by its `variant`. A nested override can select a different variant,
  for example `"Value": {"State": "Key", "Key": "U"}` inside `nested`.
  Without `State`, validation uses the child variant in the source master.
  Field and Keycap use `Key` in the Key variant and `Value` in numeric variants.
  Inactive text properties are excluded from Export and rejected on input.
- Frames and rectangles use pixel coordinates, sizes, optional radius, constraints
  and paints. Auto Layout controls child positions. An image paint's `imageHash`
  in JSON is a portable slot name. The plugin obtains a real hash from Figma
  when it writes the paint. Export reads the actual bytes from each used slot.
  Image paints must match the bundled layer, paint list, zero-based index
  and slot name. The lake and avatar use `fills[0]` and the Classic tile uses
  `fills[1]`. Other positions can hold supported non-image paints. Import and
  Update check the complete input against these slots before writing.
- The component list in the **bundled** model is in dependency order. A master
  must exist before a later master can instantiate it. Navigation is wired after
  the screens exist. State changes use `CHANGE_TO`, screen links use `NAVIGATE`.
- The gallery boards are generated previews. Their layout lives in `gallery()`.
  The durable design consists of the styles, masters and screen layers.

## Operation flow

Opening the plugin calls `figma.showUI`. The panel sends a message with `action`,
`model` and `selection`. A null source selects the bundled model. The sandbox
serializes operations with a busy flag. It sends a success, error or download
message. The UI handles local file access using a file input, a Blob download
and a selectable text fallback.

**Import** checks for one empty page and conflicting Bedrock styles. It resolves
fonts before creating styles, maps image slots to image hashes, builds Foundations,
creates Components and draws Screens. Native Figma objects remain editable
after the plugin closes. The screens marker is written after navigation succeeds.

**Export** loads the managed pages, resolves the local styles and walks the
supported live layers into a fresh copy of the bundled model. It reads linked
colors, font faces, sizes, line heights, supported effects, geometry, visibility,
uniform radii, supported paints and strokes, spacing, text, instance choices
and nested overrides. It validates the result before returning it to the UI.
Export does not annotate, rebuild or select objects. Different bitmaps cannot
occupy the same portable image slot in one export.

Export checks `overrides` for the managed instance's ID, including nested
control IDs reported on the parent instance. For example,
`"nested": {"Enabled": {"opacity": 0.4}}` changes just the switch opacity.
This numeric field is independent of text and variant properties. Direct
values from 0 to 1 are portable even when they match the current master.
Inherited values are omitted. During a variant swap, Update carries a local
opacity override by relative slot path, such as `toggle-column/enabled`, unless
the source supplies a new value. Without an override, the new variant controls
opacity.

**Update** validates a complete input, then resolves the checked targets and
required fonts before writing. It resolves uniquely tagged Foundations
captions for selected colors and typography, then loads their current fonts
alongside the fonts needed by the selected layers. Skipped captions require
no font load. Missing fonts stop the operation before any legacy tags,
styles, layers or captions change. For the shared `lake` slot it compares the
incoming image hashes for checked backgrounds with the live hashes for unchecked
backgrounds. A conflict or misplaced background image stops the operation
before any style or layer write.
It applies supported properties to existing nodes,
preserving their Figma IDs, prototype links and extra children. Selecting a set
updates all its variants. Selecting a screen applies its instance values using
the current document's styles and masters. After setting the parent variant,
Update reads the managed nested properties from its live main component and
applies explicit source overrides on top. If the live variant cannot show a
supplied text binding, Update uses the source child variant. An explicit nested
variant takes precedence. Import and Update set the variant first and reapply
active text after a swap, even when the previous property value matches.
For a linked Module row, Header or Classic dock swap, Update checks each link
slot on the current instance, its master and the destination master before
writing styles, legacy tags or layers. This includes screen-only selections.
It saves the live instance reactions during this check, then restores missing
reactions on the corresponding new children and keeps reactions already present.
If a variant-only override activates a binding absent from the local master,
the text follows the property value Figma supplies after the swap.
Update leaves unrelated overrides alone.
Updating shared resources propagates through Figma's normal inheritance.
There is no background sync or general three-way merge.

### Identity, compatibility and limitations

- New files use `bedrock-menu-layer` plugin data for the library and layer paths.
  The Foundations page uses `bedrock-menu-samples = 1` to require tags on the
  board and its paint, size and face captions, even if the board is replaced.
  Sample refresh skips missing or ambiguous tags at every level. Untagged
  legacy captions remain untouched even if their names and styles match.
  Updates to the shared styles still apply to all linked layers.
  The Screens page holds `bedrock-menu-screens = 1` and the imported path table.
  The original generator only wrote the screens marker. Its fallback uses the
  original Components page, names, node types and sibling order for repeated
  names. After preflight and before any rename, Update writes layer paths on
  the selected legacy components and screens, including repeated siblings.
  Later operations use those paths. Unselected scopes retain their original
  fallback until updated. Export never writes tags. Missing or ambiguous
  targets stop the operation.
- Nested control names are keys in the JSON file. In the document, Export and
  Update follow the managed slot path through each containing frame. Update
  checks the instance, its current master and any destination variant before
  writing, even for a screen-only selection. When instance descendants lack
  tags, a unique sibling of the same name and type can match the master.
  Repeated names require a unique tagged slot on the master and matching child
  order, names, types and any available tags on the instance. Ambiguous legacy
  controls and duplicate slot tags stop the operation.
- Keep the original local style names under `Bedrock / `. Detached instances,
  changed nested-control names, new component families, custom mixed text runs,
  mixed corner radii and arbitrary Figma constructs are outside version 1.
  Extra children in managed frames are counted and skipped. Unmanaged pages,
  gallery edits, layer reordering and custom prototype edits are outside the model.
- The SVG path table describes imported artwork. Export does not reverse-engineer
  modified vectors. Update does not rebuild vector paths, recreate deleted
  links, change component property schemas or rescale instances. Import into
  a new draft for those changes.
- Validation catches unsupported versions, incompatible hierarchies, invalid
  references and common invalid values. Figma still validates native properties
  at write time. Calls are asynchronous. A runtime failure can leave partial
  changes. Successful writes call `figma.commitUndo()`. Keep a local Figma copy
  before applying updates.

## Verification

[Document tests](tests/studio.test.cjs) run the shipped JavaScript in a Node VM
against a [Figma API double](tests/fixture.cjs). They cover blank-file protection,
prototype wiring after renames and variant swaps in tagged and legacy files,
image slot validation, direct and inherited opacity on rows and nested controls,
same-name switches in both orders, missing instance tags, ambiguous legacy paths,
a manual-edit round trip, selective updates, nested defaults, visible Field and
Keycap text after variant changes, conflicting backgrounds, sample identities,
missing caption fonts, invalid data, duplicate targets and repeated updates
of renamed legacy layers. The [panel test](tests/panel.test.cjs)
runs the packaged UI script against a small DOM double and exercises its JSON
download and selection messages, the exact UTF-8 size limit and recovery
after an oversized export.

Offline tests do not verify Figma Desktop's sandbox, actual font metrics,
layout engine, native file dialogs or undo history. For a live acceptance check
use disposable drafts, import the bundle, edit a nested value and switch, export,
reimport into a second draft and compare. Update a single style and then a single
screen. Check that the other screen retains its manual changes, the Home-to-Zoom
prototype still works and the page count stays at three.
