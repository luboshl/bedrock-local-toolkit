// Bedrock Menu Studio. All document operations run in Figma's plugin sandbox.
const marker = 'bedrock-menu-screens';
const tag = 'bedrock-menu-layer';
const bundled = JSON.parse(__html__.slice(__html__.indexOf('{'), __html__.indexOf('</script>')));
const groups = ['colors', 'typography', 'effects', 'components', 'screens'];
const keys = Object.keys;
const clone = value => JSON.parse(JSON.stringify(value));
const own = (obj, key) => Object.prototype.hasOwnProperty.call(obj, key);
const finite = value => Number.isFinite(value) && Math.abs(value) <= 100000;
const positive = value => finite(value) && value > 0;
const alpha = value => finite(value) && value >= 0 && value <= 1;
const record = value => value && typeof value === 'object' && !Array.isArray(value);
const hexColor = value => typeof value === 'string' && /^[0-9a-f]{6}$/i.test(value);
const scope = (group, key) => group + '/' + key;

function check(ok, message) {
  if (!ok) throw new Error(message);
}
function sameKeys(data, reference, path) {
  check(record(data) && keys(data).length === keys(reference).length &&
    keys(reference).every(k => own(data, k)), 'Unexpected or missing keys in ' + path + '.');
}
function imageSlot(base, index) {
  const paint = base && base[index];
  return paint && paint.type === 'IMAGE' && paint.imageHash;
}
function validatePaints(paints, base, where) {
  check(Array.isArray(paints), where);
  for (let i=0; i<paints.length; i++) {
    const p = paints[i];
    if (p.type === 'SOLID') {
      check(alpha(p.color.r) && alpha(p.color.g) && alpha(p.color.b) &&
        (p.opacity === undefined || alpha(p.opacity)), where);
    } else if (p.type === 'IMAGE') {
      const key = imageSlot(base,i);
      check(key && p.imageHash === key, where + ' / unsupported image slot at index ' + i);
      check(['FILL', 'FIT', 'TILE', 'CROP'].includes(p.scaleMode), where);
    } else {
      check(p.type === 'GRADIENT_LINEAR' && Array.isArray(p.gradientStops) && p.gradientStops.length >= 2 &&
        p.gradientStops.every(stop => alpha(stop.position) && ['r','g','b','a'].every(k => alpha(stop.color[k]))) &&
        p.gradientTransform.length === 2 && p.gradientTransform.every(row => row.length === 3 && row.every(finite)), where);
    }
  }
}
function master(model, component, variant) {
  const set = model.components[component];
  return set.variants ? set.variants[variant] : set;
}
function descendants(spec) {
  const result = [];
  for (const child of spec.children || []) {
    result.push(child);
    for (const item of descendants(child)) result.push(item);
  }
  return result;
}
function bindings(model, component, variant) {
  return descendants(master(model,component,variant)).map(layer => layer.bind).filter(Boolean);
}
function validateProps(model, spec, properties, where, nestedOverride = false) {
  check(record(properties), where);
  const component = model.components[spec.component], property = component.property;
  const hasVariant = nestedOverride && property && own(properties,property);
  const variant = hasVariant ? properties[property] : spec.variant;
  if (component.variants) check(typeof variant === 'string' && own(component.variants,variant), where);
  const allowed = bindings(model,spec.component,variant);
  if (!nestedOverride) check(allowed.every(k => own(properties,k)),where);
  for (const k of keys(properties)) {
    if (nestedOverride && k === 'opacity') {
      check(alpha(properties[k]), where + ' (opacity)');
      continue;
    }
    check(typeof properties[k] === 'string' && (allowed.includes(k) ||
      (hasVariant && k === property)), where + ' (' + k + ')');
  }
}
// Version 1 accepts the shipped hierarchy. A missing row must never shift an
// update to the next control. Data files cannot introduce executable markup.
function validate(model) {
  check(record(model) && model.schemaVersion === 1, 'Expected a Menu Studio JSON file, schemaVersion 1.');
  sameKeys(model, bundled, 'design');
  for (const g of groups.concat(['images', 'paths'])) sameKeys(model[g], bundled[g], g);
  for (const k of keys(model.images)) {
    const data = model.images[k];
    check(typeof data === 'string' && data.length > 10 && /^[A-Za-z0-9+/]+=*$/.test(data), 'Invalid image ' + k);
  }
  for (const k of keys(model.paths)) {
    check(typeof model.paths[k] === 'string' && /^[Mm][MmLlHhVvCcSsQqTtAaZz0-9eE+.,\s-]+$/.test(model.paths[k]), 'Invalid path ' + k);
  }
  for (const k of keys(model.colors)) {
    const c = model.colors[k];
    check(Array.isArray(c) && hexColor(c[0]) && alpha(c[1]), 'Invalid color ' + k);
  }
  for (const k of keys(model.typography)) {
    const t = model.typography[k];
    check(positive(t.size) && Array.isArray(t.fonts) && t.fonts.length &&
      t.fonts.every(f => Array.isArray(f) && f.length === 2 && f.every(s => typeof s === 'string' && s)) &&
      (t.lineHeight.unit === 'AUTO' || (['PIXELS','PERCENT'].includes(t.lineHeight.unit) &&
      positive(t.lineHeight.value))), 'Invalid typography ' + k);
  }
  for (const k of keys(model.effects)) {
    const list = model.effects[k];
    check(Array.isArray(list) && list.every(e => finite(e.radius) && e.radius >= 0 &&
      typeof e.visible === 'boolean' && (['LAYER_BLUR','BACKGROUND_BLUR'].includes(e.type) ||
      (['DROP_SHADOW','INNER_SHADOW'].includes(e.type) && finite(e.offset.x) && finite(e.offset.y) &&
      ['r','g','b','a'].every(channel => alpha(e.color[channel]))))), 'Invalid effect ' + k);
  }
  function layer(s, base, path) {
    const error = 'Invalid layer at ' + path;
    check(s.type === base.type && typeof s.name === 'string' && s.name.length > 0, error);
    for (const k of ['x','y','paddingLeft','paddingRight','paddingTop','paddingBottom','itemSpacing',
      'cornerRadius','strokeWeight','strokeBottomWeight','layoutGrow','stroke']) {
      if (own(s,k)) check(finite(s[k]), error + ' / ' + k);
    }
    for (const k of ['slot','component','bind','layoutMode','path']) check(s[k] === base[k], error + ' / ' + k);
    for (const k of ['x','y']) check(own(s,k) === own(base,k), error + ' / ' + k);
    for (const k of ['cornerRadius','strokeWeight','strokeBottomWeight','stroke']) {
      if (own(s,k)) check(s[k] >= 0, error + ' / ' + k);
    }
    if (own(s,'strokeAlign')) check(['CENTER','INSIDE','OUTSIDE'].includes(s.strokeAlign), error);
    if (own(s,'layoutGrow')) check([0,1].includes(s.layoutGrow), error);
    if (s.constraints) {
      const modes = ['MIN','MAX','CENTER','STRETCH','SCALE'];
      check(modes.includes(s.constraints.horizontal) && modes.includes(s.constraints.vertical),error);
    }
    if (s.type !== 'INSTANCE') check(positive(s.width) && positive(s.height), error);
    if (s.type === 'COMPONENT') check(s.name === base.name, error);
    if (s.caption) check(finite(s.caption.x) && finite(s.caption.y), error);
    if (s.type === 'TEXT') check(typeof s.characters === 'string' && own(model.typography, s.style) &&
      ['LEFT','CENTER','RIGHT','JUSTIFIED'].includes(s.textAlignHorizontal), error);
    if (s.type === 'SVG') check(Array.isArray(s.view) && s.view.length === 2 && s.view.every(positive) &&
      (own(model.colors,s.color) || hexColor(s.color)) && finite(s.stroke), error);
    if (own(s,'opacity')) check(alpha(s.opacity), error);
    if (own(s,'visible')) check(typeof s.visible === 'boolean', error);
    if (s.fill) check(own(model.colors,s.fill), error);
    if (s.effect) check(own(model.effects,s.effect), error);
    if (s.fills) validatePaints(s.fills, base.fills, error + ' / fills');
    if (s.strokes) validatePaints(s.strokes, base.strokes, error + ' / strokes');
    if (s.type === 'INSTANCE') {
      const component = model.components[s.component];
      check(component.variants ? own(component.variants,s.variant) : !s.variant, error);
      check(s.width === undefined && s.height === undefined && s.scale === base.scale, error);
      if (base.properties || own(s,'properties')) validateProps(model,s,s.properties,error);
      for (const name of keys(s.nested || {})) {
        const child = descendants(master(model,s.component,s.variant)).find(n => n.type === 'INSTANCE' && n.name === name);
        check(child, error + ' / ' + name);
        validateProps(model,child,s.nested[name],error,true);
      }
    }
    check(JSON.stringify(s.links) === JSON.stringify(base.links) && s.target === base.target, error + ' / prototype');
    check((s.children || []).length === (base.children || []).length, error + ' / children');
    (s.children || []).forEach((child,i) => layer(child,base.children[i],path + '/' + base.children[i].name));
  }
  for (const name of keys(model.components)) {
    const set = model.components[name], base = bundled.components[name];
    if (base.variants) {
      sameKeys(set.variants,base.variants,name);
      check(set.property === base.property && positive(set.width) && positive(set.height) &&
        finite(set.x) && finite(set.y), 'Invalid set ' + name);
      for (const v of keys(set.variants)) layer(set.variants[v],base.variants[v],name + '/' + v);
    } else layer(set,base,name);
  }
  for (const name of keys(model.screens)) layer(model.screens[name],bundled.screens[name],name);
}

function rgb(hex) {
  const value = parseInt(hex,16);
  return { r: (value >> 16) / 255, g: ((value >> 8) & 255) / 255, b: (value & 255) / 255 };
}
function hex(rgb) {
  return [rgb.r,rgb.g,rgb.b].map(n => ('0' + Math.round(n * 255).toString(16)).slice(-2)).join('').toUpperCase();
}
function solid(value, opacity = 1) {
  return { type: 'SOLID', color: rgb(value), opacity };
}
async function fontsFor(model, wanted) {
  const fonts = await figma.listAvailableFontsAsync(), result = {};
  for (const k of wanted) {
    for (const pair of model.typography[k].fonts) {
      const font = fonts.find(f => f.fontName.family === pair[0] && f.fontName.style === pair[1]);
      if (!font) continue;
      try {
        await figma.loadFontAsync(font.fontName);
        result[k] = font.fontName;
        break;
      } catch (_) { /* Continue through the design's fallback list. */ }
    }
    check(result[k], 'No available font for ' + k + '. Check the font list in the JSON file.');
  }
  return result;
}
const styleGroups = groups.slice(0,3);
async function localStyles() {
  const lists = await Promise.all([figma.getLocalPaintStylesAsync(),figma.getLocalTextStylesAsync(),figma.getLocalEffectStylesAsync()]);
  const result = {};
  styleGroups.forEach((g,i) => {
    const map = result[g] = {};
    for (const style of lists[i]) {
      const name = style.name.replace(/^Bedrock\s*\/\s*/, '');
      if (style.name === name || !own(bundled[g],name)) continue;
      check(!map[name], 'Duplicate Bedrock style ' + name);
      map[name] = style;
    }
  });
  return result;
}
function writeStyle(group, name, style, value, fonts) {
  if (group === 'colors') style.paints = [solid(value[0],value[1])];
  if (group === 'effects') style.effects = value;
  if (group === 'typography') {
    style.fontName = fonts[name];
    style.fontSize = value.size;
    style.lineHeight = value.lineHeight;
  }
}
function createStyles(model, styles, fonts) {
  for (const g of styleGroups) {
    for (const k of keys(model[g])) {
      const style = g === 'colors' ? figma.createPaintStyle() :
        g === 'typography' ? figma.createTextStyle() : figma.createEffectStyle();
      style.name = 'Bedrock / ' + k;
      writeStyle(g,k,style,model[g][k],fonts);
      styles[g][k] = style;
    }
  }
}
function readStyles(model, styles) {
  for (const k of keys(model.colors)) {
    const paints = styles.colors[k].paints;
    check(paints.length === 1 && paints[0].type === 'SOLID', 'Expected a solid color in ' + k);
    model.colors[k] = [hex(paints[0].color), paints[0].opacity === undefined ? 1 : paints[0].opacity];
  }
  for (const k of keys(model.effects)) model.effects[k] = styles.effects[k].effects;
  for (const k of keys(model.typography)) {
    const s = styles.typography[k], t = model.typography[k];
    const face = [s.fontName.family,s.fontName.style];
    t.fonts = [face].concat(t.fonts.filter(f => f[0] !== face[0] || f[1] !== face[1]));
    t.size = s.fontSize;
    t.lineHeight = s.lineHeight;
  }
}

function imageHashes(model) {
  const images = {};
  for (const k of keys(model.images)) images[k] = figma.createImage(figma.base64Decode(model.images[k])).hash;
  return images;
}
function paintsWithHashes(list, images) {
  return list.map(p => p.type === 'IMAGE' ? Object.assign({},p,{ imageHash: images[p.imageHash] }) : p);
}
function instanceKey(s) {
  return s.component + (s.variant ? '/' + s.variant : '');
}
function properties(instance, data, force = false) {
  if (!data) return false;
  const changes = {};
  for (const name of keys(data)) {
    const key = keys(instance.componentProperties).find(k => k.split('#')[0] === name);
    check(key, 'Missing property ' + name + ' on ' + instance.name);
    if (force || instance.componentProperties[key].value !== data[name]) changes[key] = data[name];
  }
  if (!keys(changes).length) return false;
  instance.setProperties(changes);
  return true;
}
// Instance descendants can lack plugin data. A tagged master can disambiguate
// repeated names by position only when the instance mirrors its child order.
function instanceChild(parent,main,source,id) {
  const children = parent.children;
  const tagged = children.filter(n => n.getPluginData(tag) === id);
  if (tagged.length) {
    const node = unique(tagged,id);
    check(node.type === source.type,'Unexpected layer type at ' + id);
    return node;
  }
  const same = n => n.type === source.type && n.name === source.name;
  const originals = main.children, matches = children.filter(same);
  let node;
  if (originals.filter(same).length === 1) node = unique(matches,id);
  else {
    check(source.getPluginData(tag) === id && children.length === originals.length &&
      children.every((n,i) => n.type === originals[i].type && n.name === originals[i].name &&
        (!n.getPluginData(tag) || n.getPluginData(tag) === originals[i].getPluginData(tag))),
      'Ambiguous ' + id);
    node = children[originals.findIndex(n => n.id === source.id)];
  }
  check(!node.getPluginData(tag),'Missing nested layer ' + id);
  return node;
}
function nestedControls(ctx,component,variant,main,instance) {
  const prefix = scope('components',component) + '/' + variant;
  const controls = [];
  function walk(base,s,parent,copy,path) {
    for (let i=0; i<(base.children || []).length; i++) {
      const layer = base.children[i], child = s.children[i];
      if (layer.type !== 'INSTANCE' && !descendants(layer).some(n => n.type === 'INSTANCE')) continue;
      const slot = path + '/' + layer.slot, id = prefix + slot;
      const source = locate(parent,id,layer.name,layer.type,ctx.legacy);
      if (!source.getPluginData(tag)) {
        unique(parent.children.filter(n => n.type === layer.type && n.name === layer.name),id);
      }
      const target = copy && instanceChild(copy,parent,source,id);
      if (layer.type === 'INSTANCE') controls.push({slot,child,source,target});
      else walk(layer,child,source,target,slot);
    }
  }
  walk(master(bundled,component,variant),master(ctx.model,component,variant),main,instance,'');
  return controls;
}
function directOpacity(node, parent = node) {
  const matches = o => o.id === node.id && o.overriddenFields.includes('opacity');
  if (parent.overrides.some(matches) || (parent !== node && node.overrides.some(matches))) return node.opacity;
}
function applyNested(model,node,s,creating,savedOpacity,controls) {
  // The parent variant has already been applied. Read its live master, which
  // may include local edits or component updates made earlier in this operation.
  for (const {slot,child,source,target} of controls) {
    const overrides = s.nested && s.nested[child.name];
    if (creating && !overrides) continue;
    const defaults = creating ? {} : values(model,source,child);
    const property = model.components[child.component].property;
    // A screen can supply Key text while the local master still uses Number.
    // Use the source variant when the live one cannot display the override.
    let variant = defaults[property] || child.variant;
    const localBindings = bindings(model,child.component,variant);
    if (overrides && keys(overrides).some(k => k !== property && k !== 'opacity' && !localBindings.includes(k))) {
      variant = child.variant;
    }
    if (overrides && own(overrides,property)) variant = overrides[property];
    let opacity = savedOpacity.get(slot);
    if (overrides && own(overrides,'opacity')) opacity = overrides.opacity;
    else if (!creating && opacity === undefined && property && target.componentProperties[property].value !== variant) {
      opacity = directOpacity(target,node);
    }
    const changed = property && properties(target,{[property]:variant});
    const text = {};
    for (const k of bindings(model,child.component,variant)) {
      if (overrides && own(overrides,k)) text[k] = overrides[k];
      else if (own(defaults,k)) text[k] = defaults[k];
      // A variant-only override may activate a property absent from the master.
      else if (changed) text[k] = values(model,target,child)[k];
    }
    // A swap replaces bound layers even if Figma remembers a previous value.
    properties(target,text,changed);
    if (opacity !== undefined) target.opacity = opacity;
  }
}
function svg(model, spec) {
  const color = '#' + (own(model.colors,spec.color) ? model.colors[spec.color][0] : spec.color);
  const frame = figma.createNodeFromSvg('<svg width="' + spec.view[0] + '" height="' + spec.view[1] +
    '" xmlns="http://www.w3.org/2000/svg"><path d="' + model.paths[spec.path] +
    '" fill-rule="evenodd" stroke-linecap="round" stroke-linejoin="round"' +
    (spec.stroke ? ' stroke="' + color + '" stroke-width="' + spec.stroke + '"' : '') +
    ' fill="' + (spec.filled ? color : 'none') + '"/></svg>');
  frame.rescale(spec.width / spec.view[0]);
  frame.clipsContent = false;
  return frame;
}
function geometry(n,s) {
  if (s.width !== undefined && (n.width !== s.width || n.height !== s.height)) n.resize(s.width,s.height);
  if (s.x !== undefined) n.x = s.x;
  if (s.y !== undefined) n.y = s.y;
}

// Version 1 link keys identify slots by their original name in each variant.
// Untagged instances follow the bundled order. With extra layers, project the
// tagged master's slots just as for the nested controls on the same row.
function linkLayer(instance,component,variant,key,main = null) {
  const base = master(bundled,component,variant);
  check(base,'Unexpected variant on ' + instance.name);
  const index = base.children.findIndex(c => c.name === key);
  const spec = base.children[index];
  const id = scope('components',component) + '/' + variant + '/' + spec.slot;
  const type = spec.type === 'SVG' ? 'FRAME' : spec.type;
  // Only legacy masters and instance copies can lack a managed child tag.
  if (instance.type === 'COMPONENT' && instance.getPluginData(tag)) {
    return locate(instance,id,spec.name,type,false);
  }
  const children = instance.children;
  const tagged = children.filter(c => c.getPluginData(tag) === id);
  if (!tagged.length && children.length !== base.children.length && main && main.getPluginData(tag)) {
    const source = locate(main,id,spec.name,type,false);
    return instanceChild(instance,main,source,id);
  }
  const layer = tagged.length ? unique(tagged,id) :
    children.length === base.children.length && children[index];
  check(layer && layer.type === type && (!layer.getPluginData(tag) || layer.getPluginData(tag) === id),
    'Missing prototype layer ' + id);
  return layer;
}
async function applyLayer(ctx, n, s, creating, controls = [], links = []) {
  const styles = ctx.styles;
  if (s.type === 'INSTANCE') {
    const set = ctx.model.components[s.component];
    const previous = !creating && set.variants && n.componentProperties[set.property].value;
    const swapping = previous && previous !== s.variant;
    // A replacement control inherits from the new variant unless the previous
    // control had its own override or the incoming file supplies one.
    const savedOpacity = new Map();
    if (swapping) {
      for (const {slot,target} of controls) {
        const opacity = directOpacity(target,n);
        if (opacity !== undefined) savedOpacity.set(slot,opacity);
      }
    }
    const changed = !creating && set.variants && properties(n,{ [set.property]: s.variant });
    if (creating && s.scale) n.rescale(s.scale);
    properties(n,s.properties,changed);
    // Keep preflight identities through master edits. Only a new or swapped
    // parent needs fresh descendants.
    const main = creating ? ctx.masters[instanceKey(s)] : swapping && await n.getMainComponentAsync();
    if (main) controls = nestedControls(ctx,s.component,s.variant,main,n);
    applyNested(ctx.model,n,s,creating,savedOpacity,controls);
    for (const {key,reactions} of links) {
      const layer = linkLayer(n,s.component,s.variant,key,main);
      const current = layer.reactions || [];
      const missing = reactions.filter(r => !current.some(c => JSON.stringify(c) === JSON.stringify(r)));
      if (missing.length) await layer.setReactionsAsync([...current,...missing]);
    }
  } else if (s.type === 'SVG') {
    if (own(styles.colors,s.color)) {
      const style = styles.colors[s.color].id;
      for (const shape of n.findAll(c => c.type === 'VECTOR')) {
        if (s.filled && shape.fills.length) await shape.setFillStyleIdAsync(style);
        if (s.stroke && shape.strokes.length) await shape.setStrokeStyleIdAsync(style);
      }
    }
  } else {
    if (s.type === 'TEXT') {
      const t = styles.typography[s.style];
      n.fontName = t.fontName;
      n.fontSize = t.fontSize;
      n.characters = s.characters;
      n.textAutoResize = 'NONE';
      n.textAlignVertical = 'CENTER';
      n.textAlignHorizontal = s.textAlignHorizontal;
      await n.setTextStyleIdAsync(t.id);
    } else {
      n.cornerRadius = s.cornerRadius || 0;
      if ('clipsContent' in n) n.clipsContent = !!s.clipsContent;
    }
    if (s.fill) await n.setFillStyleIdAsync(styles.colors[s.fill].id);
    else n.fills = paintsWithHashes(s.fills || [],ctx.images);
    if (s.effect) await n.setEffectStyleIdAsync(styles.effects[s.effect].id);
    else if (!creating && n.effectStyleId) await n.setEffectStyleIdAsync('');
    if (s.layoutMode) {
      n.layoutMode = s.layoutMode;
      n.primaryAxisSizingMode = 'FIXED';
      n.counterAxisSizingMode = 'FIXED';
      n.counterAxisAlignItems = 'CENTER';
      for (const key of ['itemSpacing','paddingLeft','paddingRight','paddingTop','paddingBottom']) n[key] = s[key] || 0;
    }
    if (s.constraints) n.constraints = s.constraints;
  }
  n.name = s.name;
  if (s.type !== 'INSTANCE' || s.opacity !== undefined) n.opacity = s.opacity === undefined ? 1 : s.opacity;
  n.visible = s.visible !== false;
  if (s.strokes) {
    n.strokes = paintsWithHashes(s.strokes,ctx.images);
    if (s.strokeWeight !== undefined) n.strokeWeight = s.strokeWeight;
    if (s.strokeAlign) n.strokeAlign = s.strokeAlign;
    if (s.strokeBottomWeight !== undefined) {
      n.strokeTopWeight = n.strokeLeftWeight = n.strokeRightWeight = 0;
      n.strokeBottomWeight = s.strokeBottomWeight;
    }
  } else if (s.type !== 'INSTANCE' && s.type !== 'SVG') n.strokes = [];
  geometry(n,s);
  // Resizing an Auto Layout child can reset its growth mode.
  if (s.layoutGrow !== undefined) n.layoutGrow = s.layoutGrow;
}
async function draw(ctx,parent,s,id) {
  let n;
  switch (s.type) {
    case 'COMPONENT': n = figma.createComponent(); break;
    case 'TEXT': n = figma.createText(); break;
    case 'RECTANGLE': n = figma.createRectangle(); break;
    case 'SVG': n = svg(ctx.model,s); break;
    case 'INSTANCE': n = ctx.masters[instanceKey(s)].createInstance(); break;
    default: n = figma.createFrame();
  }
  parent.appendChild(n);
  n.setPluginData(tag,id);
  await applyLayer(ctx,n,s,true);
  for (const child of s.children || []) await draw(ctx,n,child,id + '/' + child.slot);
  if (s.target && s.type !== 'COMPONENT') ctx.links.push([n,s.target]);
  for (const k of keys(s.links || {})) {
    ctx.links.push([linkLayer(n,s.component,s.variant,k),s.links[k]]);
  }
  return n;
}
async function tap(node, target, variant = false) {
  check(node && target, 'Missing prototype destination.');
  await node.setReactionsAsync([{
    trigger: { type: 'ON_CLICK' },
    actions: [{ type: 'NODE', navigation: variant ? 'CHANGE_TO' : 'NAVIGATE', destinationId: target.id,
      transition: { type: variant ? 'SMART_ANIMATE' : 'DISSOLVE', easing: { type: 'EASE_OUT' }, duration: .16 } }]
  }]);
}
async function component(ctx,parent,name,set) {
  const id = scope('components',name);
  if (!set.variants) {
    ctx.masters[name] = await draw(ctx,parent,set,id);
    return;
  }
  const masters = [];
  for (const v of keys(set.variants)) {
    const n = await draw(ctx,parent,set.variants[v],id + '/' + v);
    ctx.masters[name + '/' + v] = n;
    masters.push(n);
  }
  const group = figma.combineAsVariants(masters,parent);
  group.name = name;
  group.setPluginData(tag,id);
  group.fills = [];
  group.strokes = [];
  group.clipsContent = false;
  geometry(group,set);
  const bindings = {};
  for (const v of keys(set.variants)) {
    const n = ctx.masters[name + '/' + v], s = set.variants[v];
    geometry(n,s);
    for (const child of s.children || []) {
      if (!child.bind) continue;
      const label = locate(n,id + '/' + v + '/' + child.slot,child.name,'TEXT',false);
      if (!bindings[child.bind]) bindings[child.bind] = group.addComponentProperty(child.bind,'TEXT',child.characters);
      label.componentPropertyReferences = { characters: bindings[child.bind] };
    }
    if (s.target) await tap(n,ctx.masters[name + '/' + s.target],true);
  }
}

// The sample boards are a view of the design. They are never used as export data.
async function gallery(ctx, page, library) {
  const { colors } = ctx.model;
  const { colors: paints, typography, effects } = ctx.styles;
  const images = ctx.images, pending = [];
  function paint(node, key) {
    pending.push(node.setFillStyleIdAsync(paints[key].id));
  }
  function effect(node, key) {
    pending.push(node.setEffectStyleIdAsync(effects[key].id));
  }
  function place(parent, node, name, x, y, w, h) {
    parent.appendChild(node);
    node.name = name;
    if (w !== undefined) node.resize(w, h);
    node.x = x;
    node.y = y;
    return node;
  }
  /** @param {FrameNode | ComponentNode | RectangleNode} [node] */
  function box(parent, name, x, y, w, h, color = '', radius = 0, node = figma.createFrame()) {
    place(parent, node, name, x, y, w, h);
    node.fills = [];
    if (color) paint(node, color);
    node.cornerRadius = radius;
    if ('clipsContent' in node) node.clipsContent = false;
    return node;
  }
  function rect(parent, name, x, y, w, h, color, radius = 0) {
    return box(parent, name, x, y, w, h, color, radius, figma.createRectangle());
  }
  function border(node, hex, opacity, weight = 2) {
    node.strokes = [solid(hex, opacity)];
    node.strokeWeight = weight;
    node.strokeAlign = 'INSIDE';
  }
  /** @param {TextNode['textAlignHorizontal']} [align] */
  function text(parent, name, content, x, y, w, h, style, color = 'White', align = 'LEFT') {
    const node = figma.createText();
    node.fontName = typography[style].fontName;
    node.fontSize = typography[style].fontSize;
    node.characters = content;
    node.textAutoResize = 'NONE';
    place(parent, node, name, x, y, w, h);
    node.textAlignVertical = 'CENTER';
    node.textAlignHorizontal = align;
    pending.push(node.setTextStyleIdAsync(typography[style].id));
    paint(node, color);
    return node;
  }
  function board(page, title, w, h) {
    const frame = box(page, title, 0, 0, w, h, 'Ink', 36);
    text(frame, 'Kicker', 'BEDROCK   /   CLIENT MENU', 56, 38, 600, 32, 'Caption', 'Ice');
    text(frame, 'Title', title, 54, 74, 800, 64, 'Heading');
    return frame;
  }
  function foundations(page) {
    const art = board(page, 'Foundations', 1410, 1320);
    page.setPluginData('bedrock-menu-samples','1');
    art.setPluginData(tag,'foundations/board');
    Object.keys(colors).forEach((key, i) => {
      const x = 56 + i % 6 * 218, y = 172 + Math.floor(i / 6) * 146;
      const swatch = rect(art, key, x, y, 198, 64, key, 14);
      border(swatch, 'FFFFFF', .17, 1);
      text(art, 'Name', key, x, y + 68, 208, 30, 'Caption');
      text(art, 'Paint', '#' + colors[key][0] + '  ' + Math.round(colors[key][1] * 100) + '%', x, y + 96, 214, 30, 'Caption', 'Muted')
        .setPluginData(tag,scope('colors',key) + '/paint');
    });
    text(art, 'Typography', 'Typography', 56, 636, 560, 56, 'Label', 'Ice');
    Object.keys(typography).forEach((key, i) => {
      const style = typography[key];
      text(art, key, key + '   ' + style.fontSize, 56, 710 + i * 62, 420, 60, key)
        .setPluginData(tag,scope('typography',key) + '/size');
      text(art, 'Face', style.fontName.family, 480, 710 + i * 62, 270, 60, 'Caption', 'Muted')
        .setPluginData(tag,scope('typography',key) + '/face');
    });
    text(art, 'Effects', 'Glass and shadows', 770, 636, 550, 56, 'Label', 'Ice');
    const scene = rect(art, 'Landscape', 770, 710, 580, 542, '', 24);
    scene.fills = [{ type: 'IMAGE', imageHash: images.lake, scaleMode: 'FILL' }];
    Object.keys(effects).forEach((key, i) => {
      const demo = box(art, key, 800, 742 + i * 98, 520, 82, key === 'Glass' ? 'Frost' : key === 'Crystal' ? 'Clear' : 'Deep', 22);
      effect(demo, key);
      text(demo, 'Name', key, 24, 0, 460, 82, 'Small');
    });
  }


  if (library) {
    const frame = board(page, 'Components', 2670, 2010);
    frame.setPluginData(tag,'library');
    for (const name of keys(bundled.components)) {
      const set = ctx.model.components[name];
      const caption = set.caption || { x: set.x, y: set.y - 52 };
      text(frame,name + ' label',name,caption.x,caption.y,600,34,'Caption','Ice');
      await component(ctx,frame,name,set);
    }
    text(frame,'Guide','Choose a variant, then edit its label or nested controls.',56,1700,1130,50,'Small','Muted');
  } else foundations(page);
  await Promise.all(pending);
}



async function importDesign(model) {
  const page = figma.currentPage;
  check(figma.root.children.length === 1 && !page.children.length && !page.getPluginData(marker),
    'Import needs one empty page. Open a new Design file or use Update.');
  const styles = await localStyles();
  check(styleGroups.every(k => !keys(styles[k]).length), 'This file already has Bedrock styles. Use a new Design file.');
  const fonts = await fontsFor(model,keys(model.typography));
  const ctx = { model, styles, images: imageHashes(model), masters: {}, links: [] };
  createStyles(model,styles,fonts);
  page.name = 'Foundations';
  page.setPluginData(tag,'foundations');
  await gallery(ctx,page,false);
  figma.viewport.scrollAndZoomIntoView(page.children);
  const library = figma.createPage();
  library.name = 'Components';
  library.setPluginData(tag,'components');
  await figma.setCurrentPageAsync(library);
  await gallery(ctx,library,true);
  figma.viewport.scrollAndZoomIntoView(library.children);
  const screens = figma.createPage();
  screens.name = 'Screens';
  await figma.setCurrentPageAsync(screens);
  const targets = {};
  for (const name of keys(model.screens)) {
    targets[name] = await draw(ctx,screens,model.screens[name],scope('screens',name));
  }
  for (const link of ctx.links) await tap(link[0],targets[link[1]]);
  screens.setPluginData('paths',JSON.stringify(model.paths));
  screens.setPluginData(marker,'1');
  figma.viewport.scrollAndZoomIntoView(screens.children);
}
function unique(list, what) {
  check(list.length === 1, (list.length ? 'Ambiguous ' : 'Missing ') + what + '. Check the design hierarchy.');
  return list[0];
}
function locate(parent,id,name,type,legacy,ordinal = 0,count = 1) {
  const matches = parent.children.filter(n => n.getPluginData(tag) === id);
  if (legacy && !matches.length && !parent.getPluginData(tag)) {
    const candidates = parent.children.filter(n => !n.getPluginData(tag) && n.name === name && n.type === type);
    check(candidates.length === count, (candidates.length > count ? 'Ambiguous ' : 'Missing ') + id + ' (' + name + ')');
    return candidates[ordinal];
  }
  const n = unique(matches,id + ' (' + name + ')');
  check(n.type === type, 'Unexpected layer type at ' + id);
  return n;
}
function collect(ctx, parent, s, base, id, ordinal = 0, count = 1) {
  const n = locate(parent,id,base.name,base.type === 'SVG' ? 'FRAME' : base.type,ctx.legacy,ordinal,count);
  ctx.pairs.push({ n, s, base, id });
  if (s.type === 'INSTANCE' || s.type === 'SVG') return;
  const children = base.children || [];
  if (n.children && n.children.length > children.length) ctx.extra += n.children.length - children.length;
  for (let i=0; i<children.length; i++) {
    const child = children[i];
    const siblings = children.filter(c => c.name === child.name && c.type === child.type);
    collect(ctx,n,s.children[i],child,id + '/' + child.slot,siblings.indexOf(child),siblings.length);
  }
}
async function inspect(model,selected,updating = false) {
  const pages = figma.root.children;
  const screens = unique(pages.filter(p => p.getPluginData(marker) === '1'),'Menu Studio Screens page');
  await screens.loadAsync();
  const legacy = !screens.getPluginData('paths');
  const library = unique(pages.filter(p => legacy ? p.name === 'Components' :
    p.getPluginData(tag) === 'components'),'Components page');
  await library.loadAsync();
  const board = locate(library,'library','Components','FRAME',legacy);
  const styles = await localStyles();
  for (const g of styleGroups) {
    for (const k of keys(model[g])) check(styles[g][k], 'Missing local style Bedrock / ' + k);
  }
  const ctx = { model, styles, legacy, screens, pairs: [], extra: 0 };
  for (const name of keys(bundled.components)) {
    const id = scope('components',name);
    if (!selected.has(id)) continue;
    const set = model.components[name], base = bundled.components[name];
    if (!base.variants) collect(ctx,board,set,base,id);
    else {
      const group = locate(board,id,name,'COMPONENT_SET',legacy);
      ctx.pairs.push({ n:group, s:set, base, id });
      for (const v of keys(base.variants)) collect(ctx,group,set.variants[v],base.variants[v],id + '/' + v);
    }
  }
  for (const name of keys(bundled.screens)) {
    const id = scope('screens',name);
    if (selected.has(id)) collect(ctx,screens,model.screens[name],bundled.screens[name],id);
  }
  async function checkFamily(n,component) {
    const main = await n.getMainComponentAsync();
    const family = main && (main.parent.type === 'COMPONENT_SET' ? main.parent : main);
    check(family && family.parent.id === board.id && (legacy && !family.getPluginData(tag) ? family.name === component :
      family.getPluginData(tag) === scope('components',component)), 'Unexpected component on ' + n.name);
    return main;
  }
  for (const pair of ctx.pairs) {
    const {n,s} = pair;
    if (s.type !== 'INSTANCE') continue;
    const main = await checkFamily(n,s.component);
    const set = bundled.components[s.component];
    if (!set.variants) continue;
    const active = n.componentProperties[set.property];
    check(active && own(set.variants,active.value),'Unexpected component on ' + n.name);
    // Resolve both sides before Update writes even a legacy tag or a style.
    // A screen-only selection also depends on the unselected live masters.
    const swapping = updating && active.value !== s.variant;
    const variants = swapping ? [active.value,s.variant] : [active.value];
    const links = swapping && s.links ? keys(s.links) : [];
    for (const variant of variants) {
      const base = set.variants[variant];
      if (!links.length && !descendants(base).some(c => c.type === 'INSTANCE')) continue;
      const id = scope('components',s.component) + '/' + variant;
      const source = locate(main.parent,id,base.name,'COMPONENT',legacy);
      const current = variant === active.value;
      if (current) check(source.id === main.id,'Unexpected component on ' + n.name);
      const controls = nestedControls(ctx,s.component,variant,source,current ? n : null);
      for (const {child,source,target} of controls) {
        await checkFamily(source,child.component);
        if (target) await checkFamily(target,child.component);
      }
      if (current) pair.controls = controls;
      // Check both masters even when the instance has its own tags. A swap
      // replaces its children, so preserve the live reactions before any edits.
      for (const key of links) linkLayer(source,s.component,variant,key);
      if (current && links.length) pair.links = links.map(key => ({
        key, reactions: linkLayer(n,s.component,variant,key,source).reactions || []
      }));
    }
  }
  return ctx;
}
function styleName(map,id,where) {
  const key = keys(map).find(k => map[k].id === id);
  check(key,'Unsupported or detached style at ' + where + '. Reapply a local Bedrock style.');
  return key;
}
function values(model,n,spec) {
  const result = {};
  const props = n.componentProperties;
  const property = model.components[spec.component].property;
  const variant = property && props[property] && props[property].value;
  const active = master(model,spec.component,variant);
  check(active,'Unexpected component on ' + n.name);
  const activeBindings = bindings(model,spec.component,variant);
  for (const k of keys(props)) {
    const name = k.split('#')[0];
    if (name === property || activeBindings.includes(name)) result[name] = props[k].value;
  }
  return result;
}
function readInstance(model,n,s,controls = []) {
  const set = model.components[s.component], p = values(model,n,s);
  // Keep direct overrides, including 1 on a translucent master. An inherited
  // opacity must stay unset so the recipient's component can still control it.
  const opacity = directOpacity(n);
  if (opacity !== undefined) s.opacity = opacity;
  if (set.variants) {
    s.variant = p[set.property];
    check(own(set.variants,s.variant),'Unexpected variant on ' + n.name);
    delete p[set.property];
  }
  if (keys(p).length) s.properties = p;
  const overrides = {};
  for (const {child,target:control} of controls) {
    const actual = values(model,control,child);
    const childOpacity = directOpacity(control,n);
    if (childOpacity !== undefined) actual.opacity = childOpacity;
    const property = model.components[child.component].property;
    // Keep active text portable even when it matches the exporting master.
    const original = s.nested && s.nested[child.name];
    if (property && actual[property] === child.variant && !(original && own(original,property))) delete actual[property];
    if (keys(actual).length) overrides[child.name] = actual;
  }
  if (keys(overrides).length) s.nested = overrides;
  else delete s.nested;
}
async function readPaints(ctx,paints,base) {
  const result = clone(paints);
  for (let i=0; i<result.length; i++) {
    const p = result[i];
    if (p.type !== 'IMAGE') continue;
    const key = imageSlot(base,i);
    check(key && p.imageHash, 'Only the bundled image slots support image fills.');
    check(!ctx.hashes[key] || ctx.hashes[key] === p.imageHash, 'Different fills share the image slot ' + key + '.');
    if (!ctx.hashes[key]) {
      const image = figma.getImageByHash(p.imageHash);
      check(image, 'Missing bitmap ' + key);
      ctx.model.images[key] = figma.base64Encode(await image.getBytesAsync());
      ctx.hashes[key] = p.imageHash;
    }
    p.imageHash = key;
  }
  return result;
}
async function readLayer(ctx, pair) {
  const { n, s, id } = pair;
  for (const k of ['x','y','width','height']) if (own(s,k)) s[k] = n[k];
  if (s.variants) return;
  s.name = n.name;
  if (!n.visible) s.visible = false;
  if (s.type === 'INSTANCE') readInstance(ctx.model,n,s,pair.controls);
  else {
    if (n.opacity !== 1 || own(s,'opacity')) s.opacity = n.opacity;
    if (s.type === 'SVG') return;
    if (s.type === 'TEXT') {
      s.characters = n.characters;
      s.style = styleName(ctx.styles.typography,n.textStyleId,id);
      s.textAlignHorizontal = n.textAlignHorizontal;
    } else {
      if (n.cornerRadius || own(s,'cornerRadius')) {
        check(finite(n.cornerRadius),'Mixed corner radii at ' + id);
        s.cornerRadius = n.cornerRadius;
      }
      if ('clipsContent' in n && (n.clipsContent || own(s,'clipsContent'))) s.clipsContent = n.clipsContent;
    }
    if (n.fillStyleId) {
      s.fill = styleName(ctx.styles.colors,n.fillStyleId,id);
      delete s.fills;
    } else {
      delete s.fill;
      if (n.fills.length || s.fills) s.fills = await readPaints(ctx,n.fills,s.fills);
    }
    if (n.effectStyleId) s.effect = styleName(ctx.styles.effects,n.effectStyleId,id);
    else delete s.effect;
    if (s.constraints) s.constraints = n.constraints;
    if (s.layoutGrow !== undefined) s.layoutGrow = n.layoutGrow;
    if (s.layoutMode) {
      check(n.layoutMode === s.layoutMode, 'Changed Auto Layout direction at ' + id);
      for (const k of ['itemSpacing','paddingLeft','paddingRight','paddingTop','paddingBottom']) {
        if (n[k] || own(s,k)) s[k] = n[k];
      }
    }
  }
  if (s.strokes || (s.type !== 'INSTANCE' && n.strokes.length)) {
    s.strokes = await readPaints(ctx,n.strokes,s.strokes);
    if (finite(n.strokeWeight)) s.strokeWeight = n.strokeWeight;
    if (n.strokeAlign) s.strokeAlign = n.strokeAlign;
    if (own(s,'strokeBottomWeight')) s.strokeBottomWeight = n.strokeBottomWeight;
  }
}
function allScopes() {
  const list = [];
  for (const g of groups) for (const k of keys(bundled[g])) list.push(scope(g,k));
  return list;
}
async function exportDesign() {
  const model = clone(bundled);
  const ctx = await inspect(model,new Set(allScopes()));
  if (!ctx.legacy) model.paths = JSON.parse(ctx.screens.getPluginData('paths'));
  ctx.hashes = {};
  readStyles(model,ctx.styles);
  for (const pair of ctx.pairs) await readLayer(ctx,pair);
  validate(model);
  return { model, extra: ctx.extra };
}

function only(matches) {
  return matches.length === 1 ? matches[0] : null;
}
async function sampleUpdates(model,selected,fonts) {
  const updates = [];
  if (![...selected].some(id => id.startsWith('colors/') || id.startsWith('typography/'))) return updates;
  const page = only(figma.root.children.filter(p => p.getPluginData(tag) === 'foundations'));
  if (!page || page.getPluginData('bedrock-menu-samples') !== '1') return updates;
  await page.loadAsync();
  const board = only(page.children.filter(c => c.getPluginData(tag) === 'foundations/board'));
  if (!board || board.type !== 'FRAME') return updates;
  const labels = board.children;
  for (const g of ['colors','typography']) {
    for (const key of keys(bundled[g])) {
      if (!selected.has(scope(g,key))) continue;
      const color = model.colors[key];
      const changes = g === 'colors' ?
        [['paint','#' + color[0] + '  ' + Math.round(color[1]*100) + '%']] :
        [['size',key + '   ' + model.typography[key].size],['face',fonts[key].family]];
      for (const [role,value] of changes) {
        const label = only(labels.filter(c => c.getPluginData(tag) === scope(g,key) + '/' + role));
        if (label && label.type === 'TEXT' && label.fontName !== figma.mixed) {
          updates.push({label,value});
        }
      }
    }
  }
  return updates;
}


// The two lake backgrounds are the only shared bitmap slot in version 1.
// Compare the projected paints, including any screen that will stay untouched.
function checkLake(ctx,selected) {
  const owners = ['Home','Zoom settings'];
  if (!owners.some(name => selected.has(scope('screens',name)))) return;
  const hashes = new Set();
  for (const name of owners) {
    const id = scope('screens',name);
    const screen = bundled.screens[name];
    const base = screen.children.find(c => c.slot === 'background');
    let paints = [];
    if (selected.has(id)) {
      const spec = ctx.model.screens[name].children.find(c => c.slot === base.slot);
      if (!spec.fill && spec.fills) paints = paintsWithHashes(spec.fills,ctx.images);
    } else {
      const frame = locate(ctx.screens,id,screen.name,screen.type,ctx.legacy);
      const background = locate(frame,id + '/' + base.slot,base.name,base.type,ctx.legacy);
      if (!background.fillStyleId) paints = background.fills;
    }
    for (let i=0; i<paints.length; i++) {
      if (paints[i].type !== 'IMAGE') continue;
      check(imageSlot(base.fills,i) === 'lake' && paints[i].imageHash,
        'Unsupported image slot in ' + name + ' background at index ' + i);
      hashes.add(paints[i].imageHash);
    }
  }
  check(hashes.size <= 1, 'The lake image is shared. Select Home and Zoom settings together or use the same bitmap on both screens.');
}

async function updateDesign(model,selection) {
  const allowed = allScopes();
  check(Array.isArray(selection) && selection.length && selection.every(k => allowed.includes(k)),
    'Select at least one valid update target.');
  const selected = new Set(selection);
  const ctx = await inspect(model,selected,true);
  const fonts = await fontsFor(model,keys(model.typography).filter(k => selected.has(scope('typography',k))));
  const samples = await sampleUpdates(model,selected,fonts);
  const required = new Map();
  for (const {label} of samples) required.set(JSON.stringify(label.fontName),label.fontName);
  for (const {n,s} of ctx.pairs) {
    if (s.type === 'TEXT') {
      check(n.fontName !== figma.mixed, 'Mixed fonts on ' + n.name);
      for (const f of [n.fontName,ctx.styles.typography[s.style].fontName]) required.set(JSON.stringify(f),f);
    }
  }
  for (const f of required.values()) await figma.loadFontAsync(f);
  ctx.images = ctx.pairs.length ? imageHashes(model) : {};
  checkLake(ctx,selected);
  // Preserve all resolved sibling identities together before any legacy rename.
  if (ctx.legacy) {
    for (const {n,id} of ctx.pairs) if (!n.getPluginData(tag)) n.setPluginData(tag,id);
  }
  for (const group of styleGroups) {
    for (const name of keys(model[group])) {
      if (selected.has(scope(group,name))) writeStyle(group,name,ctx.styles[group][name],model[group][name],fonts);
    }
  }
  for (const pair of ctx.pairs) {
    if (pair.s.variants) geometry(pair.n,pair.s);
    else await applyLayer(ctx,pair.n,pair.s,false,pair.controls,pair.links);
  }
  for (const {label,value} of samples) label.characters = value;
  return selected.size;
}

let busy = false;
figma.showUI(__html__,{width:410,height:560,themeColors:true});
figma.ui.onmessage = async message => {
  if (busy) return;
  busy = true;
  try {
    if (message.action === 'export') {
      const result = await exportDesign();
      figma.ui.postMessage({ action:'download', model:result.model, extra:result.extra });
    } else {
      const model = message.model === null ? bundled : message.model;
      validate(model);
      let text;
      if (message.action === 'import') {
        await importDesign(model);
        text = 'Created Foundations, Components and Screens.';
      } else {
        check(message.action === 'update','Unknown command.');
        const count = await updateDesign(model,message.selection);
        text = 'Updated ' + count + (count === 1 ? ' target.' : ' targets.');
      }
      figma.commitUndo();
      figma.ui.postMessage({ action:'done', text });
    }
  } catch (error) {
    console.error(error);
    figma.ui.postMessage({ action:'error', text:error.message || String(error) });
  } finally { busy = false; }
};
