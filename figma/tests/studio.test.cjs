const test = require('node:test');
const assert = require('node:assert/strict');
const {fixture,design} = require('./fixture.cjs');
const find = (n,name) => n.findOne(c => c.name === name);
const child = (s,name) => s.children.find(c => c.name === name);
const zoomRow = model => child(child(child(model.screens.Home,'Glass panel'),'Right column'),'Zoom');
const field = model => child(child(child(model.screens['Zoom settings'],'Midnight panel'),'Zoom options'),'Third-person FOV');
const style = (f,key) => Object.values(f.styles).find(s => s.name === 'Bedrock / ' + key && s.type === 'Paint');

test('Import is opt-in, requires a blank file and produces the original prototype', async () => {
  const f = fixture();
  const first = f.figma.currentPage;
  assert.equal(first.children.length,0);
  first.appendChild(f.figma.createFrame());
  await f.run('import',null,[],/one empty page/);
  assert.equal(Object.keys(f.styles).length,0);
  await f.run('export',null,[],/Missing/);
  await f.run('update',null,['colors/Cyan'],/Missing/);
  first.children = [];
  await f.run('import');
  assert.deepEqual(f.root.children.map(p => p.name),['Foundations','Components','Screens']);
  const [home,zoom,classic] = f.figma.currentPage.children;
  assert.equal(find(zoom,'Zoom options').children.length,7);
  assert.equal(find(classic,'Classic options').children.length,5);
  assert.equal(find(find(home,'Zoom'),'Next').reactions[0].actions[0].destinationId,zoom.id);
  assert.equal(find(zoom,'Back to Home').reactions[0].actions[0].destinationId,home.id);
  assert.equal(find(find(f.root,'Switch'),'State=On').reactions[0].actions[0].navigation,'CHANGE_TO');
  const before = Object.keys(f.nodes).length;
  await f.run('import',null,[],/one empty page/);
  assert.equal(Object.keys(f.nodes).length,before);
});

test('Edited layer, variant, nested controls, type, color, effect and bitmap round-trip', async () => {
  const f = fixture();
  await f.run('import');
  const [home,zoom] = f.figma.currentPage.children;
  const row = find(home,'Zoom');
  row.setProperties({'Label#1':'Magnify'});
  find(row,'Enabled').setProperties({State:'Off'});
  const setting = find(zoom,'Third-person FOV');
  find(setting,'Value').setProperties({'Value#1':'35°'});
  find(setting,'Slider').setProperties({Position:'60%'});
  find(home,'Glass panel').cornerRadius=48;
  find(home,'Glass panel').name='My glass';
  find(f.root,'Switch').children[0].cornerRadius=17;
  style(f,'Cyan').paints=[{type:'SOLID',color:{r:1,g:0,b:0},opacity:0.6}];
  Object.values(f.styles).find(s => s.name==='Bedrock / Tab').fontSize=37;
  Object.values(f.styles).find(s => s.name==='Bedrock / Glass').effects[0].radius=18;
  const avatar = find(f.root,'Avatar');
  avatar.fills[0].imageHash=f.figma.createImage(Buffer.alloc(111)).hash;
  const before = Object.keys(f.nodes).length;
  const {model,extra} = await f.run('export');
  assert.equal(extra,0);
  assert.equal(before,Object.keys(f.nodes).length);
  assert.equal(zoomRowAfterRename(model).properties.Label,'Magnify');
  assert.equal(zoomRowAfterRename(model).nested.Enabled.State,'Off');
  assert.equal(field(model).nested.Value.Value,'35°');
  assert.equal(field(model).nested.Slider.Position,'60%');
  assert.equal(child(model.screens.Home,'My glass').cornerRadius,48);
  assert.equal(model.components.Switch.variants.Off.cornerRadius,17);
  assert.equal(model.typography.Tab.size,37);
  assert.equal(model.effects.Glass[0].radius,18);
  assert.deepEqual(model.colors.Cyan,['FF0000',0.6]);
  assert.equal(model.images.avatar,Buffer.alloc(111).toString('base64'));
  const other = fixture();
  await other.run('import',model);
  assert.deepEqual((await other.run('export')).model,model);
  function zoomRowAfterRename(m) { return child(child(child(m.screens.Home,'My glass'),'Right column'),'Zoom'); }
});

test('Update changes only checked targets in place, preserving IDs and extra layers',async () => {
  const f = fixture();
  await f.run('import');
  const [home,zoom] = f.figma.currentPage.children;
  const manual = f.figma.createFrame();
  manual.name='Hand drawn';
  home.appendChild(manual);
  const title = find(zoom,'Module');
  title.characters='Hand edited';
  const next=structuredClone(design);
  next.colors.Cyan=['FF0000',0.8];
  next.colors.Gold=['000000',1];
  next.components.Switch.variants.On.cornerRadius=9;
  zoomRow(next).properties.Label='Magnify';
  await f.run('update',next,[],/at least one/);
  await f.run('update',next,['colors/Cyan','components/Switch','screens/Home']);
  const {model,extra}=await f.run('export');
  assert.equal(extra,1);
  assert.deepEqual(model.colors.Cyan,next.colors.Cyan);
  assert.deepEqual(model.colors.Gold,design.colors.Gold);
  assert.equal(model.components.Switch.variants.On.cornerRadius,9);
  assert.equal(zoomRow(model).properties.Label,'Magnify');
  assert.equal(find(home,'Hand drawn').id,manual.id);
  assert.equal(find(zoom,'Module').characters,'Hand edited');
  assert.equal(f.figma.currentPage.children[0].id,home.id);
  assert.equal(find(find(home,'Zoom'),'Next').reactions[0].actions[0].destinationId,zoom.id);
  await f.run('update',null,['screens/Home']);
  assert.equal(zoomRow((await f.run('export')).model).properties.Label,'Zoom');
});

test('Invalid input and ambiguous targets fail before any selected write',async () => {
  const f=fixture();
  for (const corrupt of [
    m=>m.schemaVersion=2,
    m=>m.colors.Cyan[0]='invalid',
    m=>m.screens.Home.children.pop(),
    m=>field(m).nested.Slider.Position='500%',
    m=>m.paths.Home='M0" onload="bad',
    m=>m.effects.Glass[0].radius=-1,
    m=>m.typography.Tab.size=0
  ]) {
    const data=structuredClone(design);
    corrupt(data);
    await f.run('import',data,[],/Invalid|Expected/);
    assert.equal(f.root.children.length,1);
    assert.equal(Object.keys(f.styles).length,0);
  }
  await f.run('import');
  const home=f.figma.currentPage.children[0];
  f.figma.currentPage.appendChild(home.copy());
  const next=structuredClone(design);
  next.colors.Cyan=['000000',1];
  await f.run('update',next,['colors/Cyan','screens/Home'],/Ambiguous/);
  assert.equal(style(f,'Cyan').paints[0].color.b,250/255);
});

test('The original page marker also works without new layer data',async () => {
  const f=fixture();
  await f.run('import');
  for(const n of Object.values(f.nodes)) n.tags={};
  f.figma.currentPage.setPluginData('bedrock-menu-screens','1');
  const {model}=await f.run('export');
  assert.equal(field(model).nested.Value.Value,'29°');
  zoomRow(model).properties.Label='Lens';
  await f.run('update',model,['screens/Home']);
  assert.equal(zoomRow((await f.run('export')).model).properties.Label,'Lens');
  find(f.figma.currentPage.children[0],'Glass panel').name='Missing';
  await f.run('export',null,[],/Missing/);
});
