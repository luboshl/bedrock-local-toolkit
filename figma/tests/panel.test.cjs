const test = require('node:test');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const { html,design,fixture } = require('./fixture.cjs');

// Execute the packaged panel in a small DOM double, including its file bridge.
function panel() {
  const inputs = [], elements = {};
  const create = tag => {
    const element = {tag,setAttribute(){},append(){},appendChild(){},classList:{toggle(){}}};
    if(tag==='input') inputs.push(element);
    return element;
  };
  for (const [,tag,id] of html.matchAll(/<(\w+)[^>]* id="([^"]+)"/g)) elements[id]=create(tag);
  elements.design.textContent=JSON.stringify(design);
  const document = {
    createElement:create, createTextNode:text=>text,
    getElementById:id=>elements[id],
    querySelectorAll:selector=>selector.endsWith(':checked') ? inputs.filter(i=>i.checked) : inputs
  };
  let message,download;
  const window = {};
  const url = {createObjectURL(blob){download=blob;return 'blob:test';},revokeObjectURL(){}};
  const parent = {postMessage:m=>{message=structuredClone(m.pluginMessage);}};
  vm.runInNewContext(html.split('<script>')[1].split('</script>')[0],{document,window,Blob,URL:url,parent});
  return {e:elements,inputs,window,message:()=>message,download:()=>download};
}

test('Packaged panel exports a Blob, reads it back and sends a scoped update',async () => {
  const f=fixture(),ui=panel(),e=ui.e;
  assert.equal(e.run.textContent,'Import design');
  assert.equal(ui.message(),undefined);
  e.run.onclick();
  assert.equal(ui.message().action,'import');
  ui.window.onmessage({data:{pluginMessage:await f.run('import',ui.message().model)}});
  e.export.onclick();
  e.run.onclick();
  assert.equal(ui.message().action,'export');
  ui.window.onmessage({data:{pluginMessage:await f.run('export')}});
  assert.equal(e.download.hidden,false);
  const blob=ui.download();
  assert.equal(blob.type,'application/json');
  assert.equal(JSON.parse(await blob.text()).images.lake,design.images.lake);
  e.update.onclick();
  assert.equal(e.run.disabled,true);
  e.file.files=[{name:'test.json',text:()=>blob.text(),size:blob.size}];
  await e.file.onchange();
  assert.equal(e.filename.textContent,'test.json');
  const box=ui.inputs.find(i=>i.value==='screens/Home');
  box.checked=true;
  box.onchange();
  assert.equal(e.run.disabled,false);
  e.run.onclick();
  const {action,model,selection}=ui.message();
  assert.deepEqual(selection,['screens/Home']);
  assert.equal(action,'update');
  ui.window.onmessage({data:{pluginMessage:await f.run(action,model,selection)}});
  assert.equal(e.status.textContent,'Updated 1 target.');
  e.reset.onclick();
  assert.equal(e.run.disabled,true);
  e.file.files=[{name:'bad.json',text:async()=>'{',size:1}];
  await e.file.onchange();
  assert.match(e.status.textContent,/Source unchanged/);
});
