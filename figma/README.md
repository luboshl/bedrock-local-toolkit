# Bedrock Menu Studio · User guide

Use this local plugin to create the Bedrock menu in Figma Design, exchange edits
as a JSON file and apply selected changes to a design you already have. The plugin
works with local components and styles on the free Starter plan. It needs no Figma
AI credits, MCP server, API key or development tools.

**If you only want to edit the same design together, share the Figma file with
edit access.** Anyone who can edit it can change text, move objects and work with
components without installing the plugin. Use the plugin on each computer that
needs to run Import, Export or Update.

## Install on this or another computer

1. Unzip the package into a permanent folder. Keep the entire `figma` folder together.
2. Open a Figma Design file in **Figma Desktop**.
3. Choose **Plugins → Development → Import plugin from manifest…** from the Figma
   menu and select [manifest.json](manifest.json).
4. Choose **Plugins → Development → Bedrock Menu Studio** to open the panel.

If the plugin is already registered from this folder, close its panel and run it
again after replacing the files. If you moved the folder, import the manifest
from the new location. Opening the panel makes no changes. Closing it leaves a
regular Figma document in your account.

## Choose an operation

| What you want to do | Operation | What changes |
| --- | --- | --- |
| Start from the supplied design or recreate an export | **Import** | Creates three pages in an empty Design file |
| Send edits to someone or save them for later | **Export** | Reads the file and prepares a local JSON download |
| Apply a new color, control or screen to an existing design | **Update** | Writes the supported properties of the items you check |

### Import into a new draft

1. Create a new Design draft with one empty page. Open the plugin.
2. On **Import**, keep **Bundled design** or click **Choose JSON…** and select a
   complete Menu Studio export. The separate files under `design/` are for developers.
3. Click **Import design** once. Wait for the success message, close the panel and
   name the draft. Open **Screens**. Use **Shift + 1** to fit the page or select a
   frame and press **Shift + 2** to zoom to it.

If Import refuses a non-empty document, open a fresh draft. Keep your existing work.

### Find and edit the menu

- **Foundations** shows the local Bedrock colors, typography and effects. Edit a
  local style to change all linked objects. Typing a new hex code into a sample
  caption only changes the caption. Update refreshes captions only when the page,
  board and caption each have a unique matching plugin tag. In older files with
  untagged samples, linked styles still update and caption text stays unchanged.
- **Components** holds the main components and their variants. Edit a master
  to change its instances. For a single row, select its instance on **Screens**
  and change **Label**. Select the nested Field or Keycap for **Value** or **Key**,
  the Slider for **Position**, or a switch for **State**.
- **Screens** contains **Home**, **Zoom settings** and **Zoom settings • Classic**.
  In Present mode, click the Zoom label or arrow on Home. Use Back or Home to
  return. Start Classic separately. Switch, Square and Favorite have interactive
  states. The other tabs, scroll bar and numeric values illustrate design states.

The design stays separate from the game. A value such as `200 ms` is a label.
Change the slider preset separately to show a matching position.

### Export edits to another computer

1. In the edited design, open **Export → Prepare JSON**.
2. Click **Save bedrock-menu.json**. If the desktop app blocks the download,
   choose **Show JSON for copying**, copy the selection and save it as a UTF-8
   text file with the `.json` extension.
3. Send this one file to the other person. It includes the images. On the other
   computer, install the plugin and use **Import → Choose JSON…** in an empty draft,
   or use **Update** in an existing Menu Studio design.

Import, Export and Update share a limit of **16 MB (16,000,000 bytes)** per
UTF-8 JSON file, including the images. If you see the
[export size warning](previews/panel-export-limit.png), replace large images
with smaller versions in the design and click **Prepare JSON** again. The panel
offers download and copy only when the file fits.

For example, one person can edit the Home labels, export the result and send it
to the other person. The recipient can load that JSON in **Update**, check only
**Screens → Home** and keep their own Zoom settings.

### Update part of an existing design

1. Make a backup first with **File → Save local copy** or duplicate the file.
2. Open **Update**. Check the source name. **Use bundled** restores the original
   source in the panel. **Choose JSON…** uses the edits in an export instead.
3. Check only the entries you want to write. The number on **Update selected**
   counts the checked items. Click it and review the result.
4. To change only the shared accent, for example, select **Colors → Cyan**.
   Leave both **Screens** and **Components** unchecked.

**Update can replace hand edits inside a checked item.** Shared styles and master
components also affect their linked instances on unchecked screens. An update to
one screen uses the existing local styles and components. Select those separately
when you also want their new definitions. If the source omits a nested text
or variant property, Update restores it from the active local variant. Updating
Home from the bundle resets the Zoom switch to the state in the local
**Module row → On** variant. An explicit switch value in the source takes precedence.

For Field and Keycap controls, select the variant before editing its text.
**Key** displays the **Key** property and **Number** displays **Value**.
Export keeps the active text. When the local master uses Number and the source
supplies Key text, a screen-only Update switches the control to Key to show it.

Update keeps existing objects and leaves extra layers in place. For example,
adding another switch named **Enabled** to a tagged **Module row** keeps the
original switch as the target for Export and Update. Duplicating the original
layer can also copy its identifier. If the plugin cannot tell the controls
apart, Update stops before applying any selection. Restore the original
hierarchy and retry. The plugin does not merge competing edits or continuously
sync files.

## What the JSON keeps

The export covers the supplied hierarchy, style values, supported geometry and
Auto Layout spacing, text, variant choices, nested control values and image slots.
Opacity set directly on an instance or nested control is saved, including
fully transparent and fully opaque values. For example, setting the **Enabled**
switch inside **Home → Zoom** to 40% opacity affects just that switch.
Inherited opacity continues to follow the main component on import. If the
file omits opacity, Update keeps your local override even when a variant
change replaces the control in the same slot.

Replace an image in its original fill position. The lake and avatar use the first
fill and the Classic background tile uses the second. Moving or duplicating an
image, including moving it to a stroke, prevents export. Import and Update reject
files with misplaced images before changing the document.

For the shared lake background, use the same image on Home and Zoom settings.
To replace it, select **Home** and **Zoom settings** together. If the update
would leave different images, the plugin stops before changing any selection.
You can rename the Zoom label, arrow and Home link layers in the main components.
Import reconnects those links even when two layers have the same display name.
When Update changes a row or navigation variant, it carries the existing links
on those buttons to the new variant. It checks the linked layers on the screen
and in both component variants before applying any selection. If a link layer
is missing, duplicated or the wrong type, restore the original layer and retry.

Installed fonts can vary by computer. The plugin tries the selected face and its
fallbacks, including Inter Bold. Update also checks the existing fonts of the
Foundations captions it will edit. Even a color change can update a caption.
If a required font is missing, Update stops before changing the document.

Keep a **Figma copy** for a complete backup. New standalone layers, new components,
reordered children, hand-edited vector paths, custom prototype links, comments,
version history and changes to the sample boards are outside the JSON format.
Avoid detaching instances or renaming local styles, variant definitions and
nested controls. Extra layers inside managed frames may be skipped on export.

## If something goes wrong

- **Missing or ambiguous layer**. Restore the original hierarchy or undo a
  duplicated managed layer. Test a copy before updating an older design.
  Keep the original names and sibling order until the first Update of each
  screen or component. Update tags the selected layers so that later exports
  and updates can find them after a rename. Export alone leaves the file unchanged.
- **Invalid file or unsupported style**. Choose a full version 1 export, restore
  the named local style or correct the indicated field and retry.
- **Interrupted operation**. Stop and inspect the file. Use **Edit → Undo** as
  needed or return to the backup. For a failed Import, start again in an empty draft.

See the [technical guide](TECHNICAL.md) for the source files, JSON contract and tests.
