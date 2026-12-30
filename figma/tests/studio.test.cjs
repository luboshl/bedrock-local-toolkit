const test = require('node:test');
const assert = require('node:assert/strict');
const {fixture,design} = require('./fixture.cjs');
const find = (n,name) => n.findOne(c => c.name === name);
const child = (s,name) => s.children.find(c => c.name === name);
const zoomRow = model => child(child(child(model.screens.Home,'Glass panel'),'Right column'),'Zoom');
const field = model => child(child(child(model.screens['Zoom settings'],'Midnight panel'),'Zoom options'),'Third-person FOV');
const style = (f,key) => Object.values(f.styles).find(s => s.name === 'Bedrock / ' + key && s.type === 'Paint');
const tag = 'bedrock-menu-layer';

async function legacyFixture() {
  const f=fixture();
  await f.run('import');
  for (const n of Object.values(f.nodes)) n.tags={};
  f.figma.currentPage.setPluginData('bedrock-menu-screens','1');
  return f;
}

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

test('Direct instance opacity round-trips and applies only to checked targets',async () => {
  const f=fixture();
  await f.run('import');
  const [home,zoom]=f.figma.currentPage.children;
  const row=find(home,'Zoom'), setting=find(zoom,'Third-person FOV');
  const master=find(find(f.root,'Module row'),'State=On');
  master.opacity=0.6;
  setting.opacity=0.3;
  for (const opacity of [0.5,0,1,0.6,0.7]) {
    if (opacity===0.7) {
      const next=structuredClone(design);
      zoomRow(next).opacity=opacity;
      field(next).opacity=0.9;
      await f.run('update',next,['screens/Home']);
    } else row.opacity=opacity;
    assert.equal(row.opacity,opacity);
    assert.equal(setting.opacity,0.3);
    const {model}=await f.run('export');
    assert.equal(zoomRow(model).opacity,opacity);
    assert.equal(field(model).opacity,0.3);
    const other=fixture();
    await other.run('import',model);
    const copy=find(other.figma.currentPage.children[0],'Zoom');
    assert.equal(copy.opacity,opacity);
    copy.main.opacity=0.2;
    assert.equal(copy.opacity,opacity);
    assert.equal(zoomRow((await other.run('export')).model).opacity,opacity);
    copy.opacity=0.4;
    await other.run('update',model,['screens/Home']);
    assert.equal(copy.opacity,opacity);
  }
});

test('Omitted instance opacity preserves inheritance and existing local edits',async () => {
  const f=fixture();
  await f.run('import');
  const row=find(f.figma.currentPage.children[0],'Zoom');
  assert.equal(zoomRow((await f.run('export')).model).opacity,undefined);
  row.main.opacity=0.65;
  assert.equal(row.opacity,0.65);
  const {model}=await f.run('export');
  assert.equal(zoomRow(model).opacity,undefined);
  const other=fixture();
  await other.run('import',model);
  const copy=find(other.figma.currentPage.children[0],'Zoom');
  assert.equal(copy.opacity,0.65);
  await other.run('update',model,['screens/Home']);
  copy.main.opacity=0.8;
  assert.equal(copy.opacity,0.8);
  copy.opacity=0.2;
  await other.run('update',model,['screens/Home']);
  assert.equal(copy.opacity,0.2);
});

test('Nested opacity round-trips from the control or its parent, including explicit endpoints',async () => {
  const f=fixture();
  await f.run('import');
  const row=find(f.figma.currentPage.children[0],'Zoom'), enabled=find(row,'Enabled');
  const master=find(row.main,'Enabled');
  master.opacity=0.6;
  for (const opacity of [0.4,0,1,0.6]) {
    enabled.opacity=opacity;
    if (opacity===0.6) {
      // Some nested edits appear as a descendant ID on the containing instance.
      Object.defineProperty(row,'overrides',{value:enabled.overrides});
      Object.defineProperty(enabled,'overrides',{value:[]});
    }
    const {model,extra}=await f.run('export');
    assert.equal(extra,0);
    assert.equal(zoomRow(model).opacity,undefined);
    assert.deepEqual(zoomRow(model).nested.Enabled,{opacity});
    const other=fixture();
    await other.run('import',model);
    const copy=find(other.figma.currentPage.children[0],'Zoom');
    const control=find(copy,'Enabled');
    assert.equal(control.opacity,opacity);
    find(copy.main,'Enabled').opacity=0.9;
    assert.equal(control.opacity,opacity);
    assert.equal(zoomRow((await other.run('export')).model).nested.Enabled.opacity,opacity);
    control.opacity=0.2;
    await other.run('update',model,['screens/Zoom settings']);
    assert.equal(control.opacity,0.2);
    await other.run('update',model,['screens/Home']);
    assert.equal(control.opacity,opacity);
  }
});

test('Inherited nested opacity stays linked and local edits survive parent and control swaps',async () => {
  const f=fixture();
  await f.run('import');
  const row=find(f.figma.currentPage.children[0],'Zoom');
  find(row.main,'Enabled').opacity=0.45;
  assert.equal(find(row,'Enabled').opacity,0.45);
  const {model}=await f.run('export');
  assert.equal(zoomRow(model).nested,undefined);
  const other=fixture();
  await other.run('import',model);
  const copy=find(other.figma.currentPage.children[0],'Zoom');
  assert.equal(find(copy,'Enabled').opacity,0.45);
  find(copy.main,'Enabled').opacity=0.7;
  assert.equal(find(copy,'Enabled').opacity,0.7);
  const next=structuredClone(design);
  zoomRow(next).variant='Off';
  await other.run('update',next,['screens/Home']);
  assert.equal(find(copy,'Enabled').opacity,1);
  find(copy,'Enabled').opacity=0;
  await other.run('update',model,['screens/Home']);
  assert.equal(find(copy,'Enabled').opacity,0);
  zoomRow(next).nested={Enabled:{State:'On',opacity:1}};
  await other.run('update',next,['screens/Home']);
  assert.equal(find(copy,'Enabled').componentProperties.State.value,'On');
  assert.equal(find(copy,'Enabled').opacity,1);
  await other.run('update',null,['screens/Home']);
  assert.equal(find(copy,'Enabled').opacity,1);
});

function extraSwitch(f,parent,first) {
  const extra=find(find(f.root,'Switch'),'State=On').createInstance();
  extra.name='Enabled';
  parent.appendChild(extra);
  if (first) parent.children.unshift(parent.children.pop());
  return extra;
}

for (const tagged of [true,false]) {
  test((tagged?'Tagged':'Untagged')+' descendants use the managed switch for export, defaults, overrides and swaps',async () => {
    for (const first of [true,false]) {
      const f=fixture();
      await f.run('import');
      const [home,zoom]=f.figma.currentPage.children;
      const row=find(home,'Zoom'), original=find(row.main,'Enabled');
      for (const master of row.main.parent.children) {
        extraSwitch(f,master,first);
        if (!tagged) {
          const create=master.createInstance.bind(master);
          master.createInstance=()=>{
            const copy=create();
            for (const n of copy.children) n.tags={};
            return copy;
          };
        }
      }
      const reactions=find(row,'Next').reactions;
      row.setProperties({State:'Off'});
      row.setProperties({State:'On'});
      await find(row,'Next').setReactionsAsync(reactions);
      const switches=()=>row.children.filter(n=>n.name==='Enabled');
      const managed=()=>switches()[first?1:0], extra=()=>switches()[first?0:1];
      managed().setProperties({State:'Off'});
      const {model}=await f.run('export');
      assert.deepEqual(zoomRow(model).nested.Enabled,{State:'Off'});
      const other=fixture();
      await other.run('import',model);
      assert.equal(find(find(other.figma.currentPage.children[0],'Zoom'),'Enabled').componentProperties.State.value,'Off');

      managed().setProperties({State:'On'});
      original.setProperties({State:'Off'});
      await f.run('update',null,['screens/Home']);
      assert.equal(managed().componentProperties.State.value,'Off');
      assert.equal(extra().componentProperties.State.value,'On');
      original.setProperties({State:'On'});
      managed().setProperties({State:'On'});
      zoomRow(model).nested.Enabled.opacity=0.25;
      await f.run('update',model,['screens/Home']);
      assert.equal(managed().componentProperties.State.value,'Off');
      assert.equal(managed().opacity,0.25);
      assert.equal(extra().componentProperties.State.value,'On');
      assert.equal(extra().opacity,1);

      managed().opacity=0.4;
      extra().opacity=0.75;
      assert.equal(zoomRow((await f.run('export')).model).nested.Enabled.opacity,0.4);
      const next=structuredClone(design);
      for (const variant of ['Off','On']) {
        zoomRow(next).variant=variant;
        await f.run('update',next,['screens/Home']);
        assert.equal(managed().opacity,0.4);
        assert.equal(extra().opacity,1);
        assert.equal(find(row,'Next').reactions[0].actions[0].destinationId,zoom.id);
      }
    }
  });
}

test('Nested switch identity includes its intermediate frame across setting variants',async () => {
  const f=fixture();
  await f.run('import');
  const row=find(f.figma.currentPage.children[1],'Zoom in time');
  const extra=extraSwitch(f,row,true);
  extra.opacity=0.75;
  const managed=()=>find(find(row,'Toggle column'),'Enabled');
  managed().opacity=0.4;
  const {model}=await f.run('export');
  const setting=child(child(child(model.screens['Zoom settings'],'Midnight panel'),'Zoom options'),'Zoom in time');
  assert.equal(setting.nested.Enabled.opacity,0.4);
  setting.variant='Toggle';
  delete setting.nested;
  await f.run('update',model,['screens/Zoom settings']);
  assert.equal(managed().opacity,0.4);
});

test('Ambiguous nested paths stop Update before styles, legacy tags or instance changes',async () => {
  for (const legacy of [false,true]) {
    for (const location of ['instance','master','destination']) {
      const f=legacy ? await legacyFixture() : fixture();
      if (!legacy) await f.run('import');
      const home=f.figma.currentPage.children[0], row=find(home,'Zoom');
      const next=structuredClone(design);
      // Only Zoom requests Off, so the destination cannot be checked by
      // preflighting another row's current variant.
      const panel=child(next.screens.Home,'Glass panel');
      for (const spec of panel.children.flatMap(n=>n.children||[])) {
        if (spec.component!=='Module row' || spec.variant!=='Off') continue;
        find(home,spec.name).setProperties({State:'On'});
        spec.variant='On';
      }
      zoomRow(next).variant='Off';
      next.colors.Cyan=['FF0000',0.5];
      const parent=location==='instance' ? row : location==='master' ? row.main : find(row.main.parent,'State=Off');
      parent.appendChild(find(parent,'Enabled').copy());
      const before=style(f,'Cyan').paints;
      await f.run('update',next,['colors/Cyan','screens/Home'],/Ambiguous/);
      assert.equal(style(f,'Cyan').paints,before);
      assert.equal(row.componentProperties.State.value,'On');
      if (legacy) assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
      await f.run('export',null,[],/Ambiguous/);
    }
  }
});

test('Untagged repeated controls need the same sibling order as the tagged master',async () => {
  const f=fixture();
  await f.run('import');
  const row=find(f.figma.currentPage.children[0],'Zoom');
  extraSwitch(f,row.main,true);
  row.setProperties({State:'Off'});
  row.setProperties({State:'On'});
  for (const n of row.children) n.tags={};
  row.children.reverse();
  const before=style(f,'Cyan').paints;
  await f.run('update',null,['colors/Cyan','screens/Home'],/Ambiguous/);
  assert.equal(style(f,'Cyan').paints,before);
  await f.run('export',null,[],/Ambiguous/);
});

test('Legacy nested controls resolve inside a unique frame before tagging a screen',async () => {
  const f=await legacyFixture();
  const row=find(f.figma.currentPage.children[1],'Zoom in time');
  const column=find(row,'Toggle column');
  row.appendChild(column.copy());
  await f.run('update',null,['screens/Zoom settings'],/Ambiguous/);
  assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
  row.children.pop();
  const extra=extraSwitch(f,row,true);
  extra.opacity=0.75;
  find(column,'Enabled').opacity=0.4;
  await f.run('update',null,['screens/Zoom settings']);
  const {model}=await f.run('export');
  const options=child(child(model.screens['Zoom settings'],'Midnight panel'),'Zoom options');
  assert.equal(child(options,'Zoom in time').nested.Enabled.opacity,0.4);
  assert.equal(extra.opacity,0.75);
});

test('Opacity alone keeps local text and variant defaults and rejects invalid alpha',async () => {
  const f=fixture();
  await f.run('import');
  const setting=find(f.figma.currentPage.children[1],'Third-person FOV');
  const target=find(setting,'Value'), local=find(setting.main,'Value');
  local.setProperties({State:'Key','Key#1':'K'});
  const next=structuredClone(design);
  field(next).nested.Value={opacity:0.35};
  await f.run('update',next,['screens/Zoom settings']);
  checkControl(target,'Key','K');
  assert.equal(target.opacity,0.35);
  field(next).nested.Value={State:'Number',Value:'42°'};
  await f.run('update',next,['screens/Zoom settings']);
  checkControl(target,'Number','42°');
  assert.equal(target.opacity,0.35);
  for (const opacity of [-0.1,1.1,'1',null]) {
    field(next).nested.Value.opacity=opacity;
    await f.run('update',next,['screens/Zoom settings'],/opacity/);
    assert.equal(target.opacity,0.35);
  }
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

test('A selected screen restores omitted nested values from its current local variant',async () => {
  const f=fixture();
  await f.run('import');
  const [home,zoom]=f.figma.currentPage.children;
  const row=find(home,'Zoom'), enabled=find(row,'Enabled');
  const local=find(find(f.root,'Module row'),'State=On');
  const slider=find(find(zoom,'Third-person FOV'),'Slider');
  slider.setProperties({Position:'60%'});
  enabled.setProperties({State:'Off'});
  enabled.opacity=0.4;
  await f.run('update',null,['screens/Home']);
  assert.equal(enabled.componentProperties.State.value,'On');
  assert.equal(enabled.opacity,0.4);
  assert.equal(slider.componentProperties.Position.value,'60%');

  find(local,'Enabled').setProperties({State:'Off'});
  await f.run('update',null,['screens/Home']);
  assert.equal(enabled.componentProperties.State.value,'Off');
  const next=structuredClone(design);
  zoomRow(next).nested={Enabled:{State:'On'}};
  await f.run('update',next,['screens/Home']);
  assert.equal(enabled.componentProperties.State.value,'On');
  assert.equal(find(local,'Enabled').componentProperties.State.value,'Off');
  // Updating the master in the same operation must use its new state.
  enabled.setProperties({State:'Off'});
  await f.run('update',null,['components/Module row','screens/Home']);
  assert.equal(find(local,'Enabled').componentProperties.State.value,'On');
  assert.equal(enabled.componentProperties.State.value,'On');
  row.setProperties({State:'Off'});
  await f.run('update',null,['screens/Home']);
  assert.equal(row.componentProperties.State.value,'On');
  assert.equal(find(row,'Enabled').componentProperties.State.value,'On');
});

function checkControl(node,state,text) {
  const binding=(state==='Key'?'Key':'Value')+'#1';
  assert.equal(node.componentProperties.State.value,state);
  assert.equal(node.componentProperties[binding].value,text);
  const label=node.findOne(n=>n.componentPropertyReferences?.characters===binding);
  assert.equal(label.characters,text);
}

for (const [family,component,index,numberRow,numberVariant] of [
  ['Field','Setting',1,'Third-person FOV','FOV'],
  ['Keycap','Classic setting',2,'In animation time','Idle']
]) {
  const screen='screens/'+Object.keys(design.screens)[index];
  const master='components/'+component;
  for (const [name,variant,state,key,text,oldState,oldText] of [
    [numberRow,numberVariant,'Key','Key','U','Number',index===1?'29°':'125'],
    ['Activation key','Key','Number','Value','73','Key','T']
  ]) {
    const row=f=>find(find(f.figma.currentPage.children[index],name),'Value');
    const control=f=>find(find(find(f.root,component),'Control='+variant),'Value');
    for (const [scope,target] of [[screen,row],[master,control]]) {
      test(family+' '+oldState+' to '+state+' on '+scope+' preserves active text through swaps',async () => {
        const f=fixture();
        await f.run('import');
        target(f).setProperties({State:state});
        target(f).setProperties({[key+'#1']:text});
        const {model}=await f.run('export');
        const other=fixture();
        await other.run('import',model);
        checkControl(target(other),state,text);
        assert.deepEqual((await other.run('export')).model,model);
        // The opposite variant still has its previous value in componentProperties.
        // Returning to it must also update the newly created visible text layer.
        for (const source of [null,model,null]) {
          await other.run('update',source,[scope]);
          if (source) checkControl(target(other),state,text);
          else checkControl(target(other),oldState,scope===screen?oldText:oldState==='Key'?'T':'5');
        }
        if (scope===master) {
          // Screen-only writes use the active source binding even if the local
          // master or the bundled recipient still has the opposite variant.
          row(f).setProperties({State:state});
          row(f).setProperties({[key+'#1']:text});
          const both=(await f.run('export')).model;
          await other.run('update',both,[screen]);
          checkControl(row(other),state,text);
          await other.run('update',both,[master,screen]);
          await other.run('update',null,[screen]);
          checkControl(row(other),oldState,oldText);
          checkControl(control(other),state,text);
          const current=(await other.run('export')).model;
          const copy=fixture();
          await copy.run('import',current);
          checkControl(row(copy),oldState,oldText);
          checkControl(control(copy),state,text);
          assert.deepEqual((await copy.run('export')).model,current);
        }
      });
    }
  }
}

test('A variant-only swap displays the remembered text when the local master lacks that binding',async () => {
  const f=fixture();
  await f.run('import');
  const target=find(find(f.figma.currentPage,'Third-person FOV'),'Value');
  target.setProperties({State:'Key'});
  target.setProperties({'Key#1':'U'});
  target.setProperties({State:'Number'});
  const next=structuredClone(design);
  field(next).nested.Value={State:'Key'};
  await f.run('update',next,['screens/Zoom settings']);
  checkControl(target,'Key','U');
  const {model}=await f.run('export');
  const copy=fixture();
  await copy.run('import',model);
  checkControl(find(find(copy.figma.currentPage,'Third-person FOV'),'Value'),'Key','U');
});

test('A conflicting lake is rejected before selected writes and can be applied to both screens',async () => {
  const f=fixture();
  await f.run('import');
  const before=(await f.run('export')).model;
  const next=structuredClone(design);
  next.images.lake=design.images.avatar;
  next.colors.Cyan=['FF0000',0.5];
  zoomRow(next).properties.Label='Changed';
  for (const screen of ['Home','Zoom settings']) {
    await f.run('update',next,['colors/Cyan','screens/'+screen],/lake.*Home.*Zoom settings/);
    assert.deepEqual((await f.run('export')).model,before);
  }
  await f.run('update',next,['screens/Home','screens/Zoom settings','colors/Cyan']);
  const {model}=await f.run('export');
  assert.equal(model.images.lake,next.images.lake);
  assert.deepEqual(model.colors.Cyan,next.colors.Cyan);
  assert.equal(zoomRow(model).properties.Label,'Changed');
  await f.run('update',next,['screens/Home']);
});

test('Import and Update reject misplaced or misnamed images before any writes',async () => {
  const blank=fixture(), live=await legacyFixture();
  const before=(await live.run('export')).model;
  const classic=Object.keys(design.screens)[2];
  const solid={type:'SOLID',color:{r:0,g:0,b:0},opacity:0.1};
  for (const [screen,change] of [
    ['Home',bg=>bg.fills.unshift(solid)],
    ['Home',bg=>bg.fills.push(bg.fills[0])],
    ['Home',bg=>bg.strokes=[bg.fills[0]]],
    ['Zoom settings',bg=>bg.fills[0].imageHash='avatar'],
    [classic,bg=>bg.fills.reverse()],
    [classic,bg=>bg.fills[1].imageHash='lake'],
    ['Home',(bg,m)=>m.screens.Home.fills=bg.fills],
    ['Home',(bg,m)=>m.components.Avatar.fills.unshift(solid)]
  ]) {
    const next=structuredClone(design);
    next.colors.Cyan=['FF0000',1];
    change(child(next.screens[screen],'Background'),next);
    await blank.run('import',next,[],/image slot/i);
    assert.equal(blank.root.children.length,1);
    assert.equal(Object.keys(blank.styles).length,0);
    await live.run('update',next,['colors/Cyan','components/Avatar','screens/'+screen],/image slot/i);
    assert.ok(Object.values(live.nodes).every(n=>!n.getPluginData(tag)));
    assert.deepEqual((await live.run('export')).model,before);
  }
});

test('A misplaced image on the unchecked lake background stops a partial update',async () => {
  const f=await legacyFixture();
  const [home,zoom]=f.figma.currentPage.children;
  const background=find(zoom,'Background');
  background.fills.unshift({type:'SOLID',color:{r:0,g:0,b:0},opacity:0.1});
  const next=structuredClone(design);
  next.colors.Cyan=['FF0000',1];
  next.screens.Home.name='Changed';
  await f.run('update',next,['screens/Home','colors/Cyan'],/image slot.*Zoom settings/i);
  assert.equal(home.name,'Home');
  assert.equal(style(f,'Cyan').paints[0].color.b,250/255);
  assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
  await f.run('update',null,['screens/Zoom settings']);
  await f.run('export');
});

test('Valid image positions allow extra solids and retain the Classic tile at index one',async () => {
  const f=fixture(), next=structuredClone(design);
  await f.run('import');
  const classic=Object.keys(next.screens)[2];
  const solid={type:'SOLID',color:{r:0,g:0,b:0},opacity:0.1};
  child(next.screens.Home,'Background').fills.push(solid);
  child(next.screens[classic],'Background').fills[0]=solid;
  next.images.tile=design.images.avatar;
  await f.run('update',next,['screens/Home','screens/'+classic]);
  const {model}=await f.run('export');
  for (const name of ['Home',classic]) {
    assert.deepEqual(child(model.screens[name],'Background').fills,child(next.screens[name],'Background').fills);
  }
  assert.equal(model.images.tile,next.images.tile);
  const other=fixture();
  await other.run('import',model);
  assert.deepEqual((await other.run('export')).model,model);
});

test('Renamed and duplicate click layer names round-trip with the original destinations',async () => {
  const f=fixture();
  await f.run('import');
  const row=find(find(f.root,'Module row'),'State=On');
  find(row,'Next').name='Chevron';
  find(row,'Divider').name='Chevron';
  find(row,'Label').name='Chevron';
  for (const [family,variant] of [['Header','Home'],['Classic dock','Tune']]) {
    const master=find(f.root,family).children.find(c=>c.name.endsWith('='+variant));
    find(master,'Home').name='Settings';
  }
  const {model}=await f.run('export');
  const other=fixture();
  await other.run('import',model);
  const [home,zoom,classic]=other.figma.currentPage.children;
  const destination=n=>n.reactions[0].actions[0].destinationId;
  const [label,,divider,arrow]=find(home,'Zoom').children;
  assert.equal(label.characters,'Zoom');
  assert.equal(destination(label),zoom.id);
  assert.equal(destination(arrow),zoom.id);
  assert.equal(divider.reactions,undefined);
  assert.equal(destination(find(zoom,'Back to Home')),home.id);
  for (const screen of [zoom,classic]) {
    const nav=find(screen,'Navigation');
    const button=nav.children.find(c=>c.getPluginData('bedrock-menu-layer').endsWith('/home'));
    assert.equal(button.name,'Settings');
    assert.equal(destination(button),home.id);
    assert.equal(nav.children.filter(c=>c.reactions).length,1);
  }
  assert.deepEqual((await other.run('export')).model,model);
});

for (const legacy of [false,true]) {
  test((legacy?'Legacy':'Tagged')+' screen swaps retain navigation on renamed click layers in both directions',async () => {
    const f=legacy ? await legacyFixture() : fixture();
    if (!legacy) await f.run('import');
    const [home,zoom,classic]=f.figma.currentPage.children;
    const back=find(zoom,'Back to Home');
    const original=back.reactions;
    for (const [screen,name,variant,indexes,destination] of [
      [home,'Zoom','Off',[0,3],zoom],
      [zoom,'Navigation','Favorites',[5],home],
      [classic,'Navigation','Home',[0],home]
    ]) {
      const instance=find(screen,name);
      const next=structuredClone(design);
      const sourceScreen=next.screens[screen.name];
      const spec=screen===home ? zoomRow(next) :
        child(screen===zoom ? child(sourceScreen,'Midnight panel') : sourceScreen,name);
      const initial=spec.variant;
      spec.variant=variant;
      const family=find(f.root,spec.component);
      for (const parent of [instance,...family.children]) {
        for (const i of indexes) parent.children[i].name='Same name';
        parent.children[screen===home ? 2 : 1].name='Same name';
      }
      const first=instance.children[indexes[0]];
      const custom=structuredClone(first.reactions[0]);
      custom.trigger={type:'ON_HOVER'};
      custom.actions[0].destinationId=classic.id;
      await first.setReactionsAsync([...first.reactions,custom]);
      for (const source of [next,null,next,next]) {
        await f.run('update',source,['screens/'+screen.name]);
        assert.equal(find(screen,name),instance);
        assert.equal(instance.componentProperties[next.components[spec.component].property].value,
          source ? variant : initial);
        for (const i of indexes) {
          const reactions=instance.children[i].reactions;
          assert.equal(reactions?.[0].actions[0].navigation,'NAVIGATE');
          assert.equal(reactions[0].actions[0].destinationId,destination.id);
          assert.equal(reactions.length,i===indexes[0] ? 2 : 1);
        }
        assert.deepEqual(instance.children[indexes[0]].reactions[1],custom);
        assert.equal(instance.children[screen===home ? 2 : 1].reactions,undefined);
        if (screen===home) assert.equal(find(instance,'Enabled').reactions[0].actions[0].navigation,'CHANGE_TO');
        assert.equal(back.reactions,original);
      }
    }
  });
}

for (const [family,index,name,variant,key] of [
  ['Module row',0,'Zoom','Off','Next'],
  ['Header',1,'Navigation','Favorites','Home'],
  ['Classic dock',2,'Navigation','Home','Home']
]) {
  test(family+' checks both link endpoints before writes and retries after repair',async () => {
    for (const legacy of [false,true]) {
      const f=legacy ? await legacyFixture() : fixture();
      if (!legacy) await f.run('import');
      const screen=f.figma.currentPage.children[index], instance=find(screen,name);
      const next=structuredClone(design), source=next.screens[screen.name];
      const spec=index===0 ? zoomRow(next) : child(index===1 ? child(source,'Midnight panel') : source,name);
      const property=next.components[family].property, initial=spec.variant;
      const destination=find(instance.main.parent,property+'='+variant);
      const reactions=find(instance,key).reactions;
      const cyan=style(f,'Cyan'), before=cyan.paints;
      spec.variant=variant;
      next.colors.Cyan=['FF0000',0.5];
      source.x+=10;
      const selection=['colors/Cyan','screens/'+screen.name];
      const reject=async error=>{
        await f.run('update',next,selection,error);
        assert.equal(cyan.paints,before);
        assert.equal(screen.x,design.screens[screen.name].x);
        assert.equal(instance.componentProperties[property].value,initial);
        if (legacy) assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
      };
      for (const parent of [instance,instance.main,destination]) {
        const layer=child(parent,key), type=layer.type;
        parent.appendChild(layer.copy());
        await reject(legacy ? /Missing prototype layer/ : /Ambiguous/);
        parent.children.pop();
        layer.type='RECTANGLE';
        await reject(/Unexpected layer type|Missing prototype layer/);
        layer.type=type;
        const slot=parent.children.indexOf(layer);
        parent.children.splice(slot,1);
        await reject(/Missing/);
        parent.children.splice(slot,0,layer);
        if (!legacy && parent!==instance) {
          const id=layer.getPluginData(tag);
          layer.setPluginData(tag,'');
          await reject(/Missing/);
          layer.setPluginData(tag,id);
        }
        assert.equal(find(instance,key).reactions,reactions);
      }
      // Unlike tagged masters, valid instance copies may lack child tags.
      child(instance,key).setPluginData(tag,'');
      await f.run('update',next,selection);
      assert.notEqual(cyan.paints,before);
      assert.equal(screen.x,source.x);
      assert.equal(instance.componentProperties[property].value,variant);
      assert.deepEqual(find(instance,key).reactions,reactions);
      assert.ok(screen.getPluginData(tag));
    }
  });
}

test('Missing Foundations fonts stop Update before styles, captions, screens and tags change',async () => {
  const f=fixture();
  const inter=f.figma.listAvailableFontsAsync;
  const rounded={family:'Arial Rounded MT Bold',style:'Regular'};
  f.figma.listAvailableFontsAsync=async()=>[{fontName:rounded},...await inter()];
  await f.run('import');
  const page=f.figma.currentPage, home=page.children[0];
  const board=f.root.children[0].children[0];
  const paint=board.findOne(n=>n.getPluginData(tag)==='colors/Cyan/paint');
  assert.deepEqual(paint.fontName,rounded);
  const next=structuredClone(design);
  next.colors.Cyan=['FF0000',0.5];
  next.typography.Heading.size=42;
  zoomRow(next).properties.Label='Changed';
  const paints=()=>structuredClone(style(f,'Cyan').paints);
  const before=paints();
  const caption=paint.characters;
  f.figma.listAvailableFontsAsync=inter;
  f.figma.loadFontAsync=async face=>{
    if (face.family===rounded.family) throw Error('Missing caption font');
  };
  await f.run('update',next,['colors/Cyan'],/Missing caption font/);
  assert.deepEqual(paints(),before);
  assert.equal(paint.characters,caption);

  // Isolate the sample font from all other selected layers. Include an
  // untagged legacy screen whose layer IDs would be persisted on success.
  delete page.tags.paths;
  const layers=[home,...home.findAll(()=>true)];
  for (const n of layers) delete n.tags[tag];
  for (const n of Object.values(f.nodes)) {
    if (n!==paint && n.fontName) n.fontName={family:'Inter',style:'Bold'};
  }
  const heading=find(board,'Heading'), size=f.styles[heading.textStyleId].fontSize;
  const original=heading.characters;
  await f.run('update',next,['colors/Cyan','typography/Heading','screens/Home'],/Missing caption font/);
  assert.deepEqual(paints(),before);
  assert.equal(f.styles[heading.textStyleId].fontSize,size);
  assert.equal(heading.characters,original);
  assert.equal(paint.characters,caption);
  assert.equal(find(home,'Zoom').componentProperties['Label#1'].value,'Zoom');
  assert.ok(layers.every(n=>!n.getPluginData(tag)));

  board.appendChild(paint.copy());
  await f.run('update',next,['colors/Cyan']);
  assert.equal(style(f,'Cyan').paints[0].opacity,0.5);
  assert.equal(paint.characters,caption);
});

test('Foundations updates only uniquely tagged samples, including color captions',async () => {
  const f=fixture();
  await f.run('import');
  const board=f.root.children[0].children[0];
  const heading=find(board,'Heading'), cyan=find(board,'Cyan');
  const face=board.children[board.children.indexOf(heading)+1];
  face.characters='Old font';
  const paint=board.children[board.children.indexOf(cyan)+2];
  const manual=f.figma.createText();
  manual.name='Heading';
  manual.characters='My heading';
  manual.fontName=heading.fontName;
  board.children.unshift(manual);
  const next=structuredClone(design);
  next.typography.Heading.size=42;
  next.colors.Cyan=['FF0000',0.5];
  const selection=['typography/Heading','colors/Cyan'];
  await f.run('update',next,selection);
  assert.equal(manual.characters,'My heading');
  assert.equal(heading.characters,'Heading   42');
  assert.equal(face.characters,'Inter');
  assert.equal(paint.characters,'#FF0000  50%');
  const duplicate=heading.copy(), otherPaint=paint.copy();
  face.characters='Keep this face';
  board.appendChild(face.copy());
  board.appendChild(duplicate);
  board.appendChild(otherPaint);
  await f.run('update',null,selection);
  for (const n of [heading,duplicate]) assert.equal(n.characters,'Heading   42');
  for (const n of [paint,otherPaint]) assert.equal(n.characters,'#FF0000  50%');
  assert.equal(face.characters,'Keep this face');
  const page=f.root.children[0];
  page.appendChild(board.copy());
  const tab=find(board,'Tab');
  const original=tab.characters;
  next.typography.Tab.size=41;
  await f.run('update',next,['typography/Tab']);
  assert.equal(tab.characters,original);
  const replacement=f.figma.createFrame();
  replacement.name='Foundations';
  const custom=tab.copy();
  custom.tags={};
  custom.characters='Custom title';
  replacement.appendChild(custom);
  page.children=[replacement];
  await f.run('update',next,['typography/Tab']);
  assert.equal(custom.characters,'Custom title');
});

test('Legacy style updates preserve every untagged caption, including unique same-style replacements',async () => {
  const f=await legacyFixture();
  const board=f.root.children[0].children[0];
  const heading=find(board,'Heading'), original=heading.characters;
  const manual=heading.copy();
  manual.characters='My heading';
  manual.x+=100;
  f.root.children[0].appendChild(heading);
  board.appendChild(manual);
  const paint=board.children[board.children.indexOf(find(board,'Cyan'))+2];
  paint.characters='My paint';
  const labels=board.children.filter(n=>n.type==='TEXT');
  const before=labels.map(n=>n.characters);
  const next=structuredClone(design);
  next.typography.Heading.size=42;
  next.typography.Tab.size=41;
  next.colors.Cyan=['FF0000',0.5];
  await f.run('update',next,['typography/Heading','typography/Tab','colors/Cyan']);
  assert.equal(manual.characters,'My heading');
  assert.equal(heading.characters,original);
  assert.deepEqual(labels.map(n=>n.characters),before);
  assert.equal(f.styles[heading.textStyleId].fontSize,42);
  assert.equal(f.styles[find(board,'Tab').textStyleId].fontSize,41);
  assert.equal(style(f,'Cyan').paints[0].opacity,0.5);
});

test('Page, board and sample tags are all required to write a caption',async () => {
  for (const missing of ['page','board','sample']) {
    const f=fixture();
    await f.run('import');
    const page=f.root.children[0], board=page.children[0], sample=find(board,'Heading');
    ({page,board,sample})[missing].tags={};
    sample.characters='Keep';
    await f.run('update',null,['typography/Heading']);
    assert.equal(sample.characters,'Keep');
  }
});

test('Invalid input and ambiguous targets fail before any selected write',async () => {
  const f=fixture();
  for (const corrupt of [
    m=>m.schemaVersion=2,
    m=>m.colors.Cyan[0]='invalid',
    m=>m.screens.Home.children.pop(),
    m=>field(m).nested.Slider.Position='500%',
    m=>field(m).nested.Value={State:'Key',Value:'35'},
    m=>field(m).nested.Value={State:'Number',Key:'V'},
    m=>field(m).nested.Value={State:'Unknown',Key:'V'},
    m=>field(m).nested.Value={Key:'V'},
    m=>child(m.components.Setting.variants.FOV,'Value').properties={Key:'V'},
    m=>child(m.components.Setting.variants.FOV,'Value').properties={},
    m=>child(m.components.Setting.variants.FOV,'Value').properties={State:'Key',Key:'V'},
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

test('Legacy export is read-only and Update retains selected identities across renames',async () => {
  const f=await legacyFixture();
  const [home,zoom]=f.figma.currentPage.children;
  const glass=find(home,'Glass panel');
  const {model}=await f.run('export');
  assert.equal(field(model).nested.Value.Value,'29°');
  assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
  const modern=fixture();
  await modern.run('import');
  find(modern.figma.currentPage.children[0],'Glass panel').name='My glass';
  const next=(await modern.run('export')).model;
  const extra=f.figma.createFrame();
  extra.name='My glass';
  home.appendChild(extra);
  for (let i=0;i<2;i++) {
    await f.run('update',next,['screens/Home']);
    assert.equal(glass.name,'My glass');
    assert.equal(glass.getPluginData(tag),'screens/Home/glass-panel');
    assert.equal(extra.getPluginData(tag),'');
    assert.equal(zoom.getPluginData(tag),'');
    assert.equal(f.figma.currentPage.getPluginData('paths'),'');
    assert.deepEqual((await f.run('export')).model,next);
  }
  glass.name='Another name';
  await f.run('update',null,['screens/Home']);
  assert.equal(glass.name,'Glass panel');
  find(zoom,'Midnight panel').name='Missing';
  await f.run('export',null,[],/Missing/);
});

test('Legacy repeated siblings retain separate slots and failed preflight writes no tags',async () => {
  const f=await legacyFixture();
  const header=find(find(f.root,'Header'),'Tab=Home');
  const dividers=header.children.filter(n=>n.name==='Divider');
  const copy=dividers[0].copy();
  header.appendChild(copy);
  await f.run('update',null,['screens/Home','components/Header'],/Ambiguous/);
  assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
  header.children.pop();
  const next=structuredClone(design);
  next.images.lake=design.images.avatar;
  await f.run('update',next,['screens/Home','components/Header'],/lake/);
  assert.ok(Object.values(f.nodes).every(n=>!n.getPluginData(tag)));
  const layers=next.components.Header.variants.Home.children.filter(c=>c.name==='Divider');
  layers[0].name='First';
  layers[1].name='Second';
  await f.run('update',next,['components/Header']);
  assert.deepEqual(dividers.map(n=>n.name),['First','Second']);
  assert.notEqual(dividers[0].getPluginData(tag),dividers[1].getPluginData(tag));
  header.children.reverse();
  await f.run('update',next,['components/Header']);
  assert.deepEqual(dividers.map(n=>n.name),['First','Second']);
  await f.run('export');
  header.appendChild(dividers[0].copy());
  await f.run('update',next,['components/Header'],/Ambiguous/);
});
