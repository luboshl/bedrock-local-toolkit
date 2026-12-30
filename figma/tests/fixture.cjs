// Minimal document model for the plugin's offline contract tests.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const read = file => fs.readFileSync(path.join(__dirname,'..',file),'utf8');
const code = read('code.js'), html = read('assets.html');
const design = JSON.parse(html.slice(html.indexOf('{'),html.indexOf('</script>')));

function fixture() {
  let id = 0, reply, lastError;
  const styles = {}, images = new Map(), nodes = {};
  class Node {
    constructor(type) {
      Object.assign(this,{ type,id:String(++id),children:[],tags:{},width:24,height:24,
        x:0,y:0,visible:true,cornerRadius:0,strokes:[],fills:[],clipsContent:false,componentProperties:{} });
      nodes[this.id] = this;
    }
    get opacity() { return this.localOpacity ?? this.inherited?.localOpacity ?? this.main?.opacity ?? 1; }
    set opacity(value) { this.localOpacity=value; }
    get overrides() {
      return this.localOpacity===undefined ? [] : [{id:this.id,overriddenFields:['opacity']}];
    }
    appendChild(n) {
      if (n.parent) n.parent.children = n.parent.children.filter(c => c !== n);
      this.children.push(n);
      n.parent = this;
    }
    findAll(pred) { return this.children.flatMap(n=>[...(pred(n)?[n]:[]),...n.findAll(pred)]); }
    findOne(pred) {
      for (const n of this.children) {
        if (pred(n)) return n;
        const found = n.findOne(pred);
        if (found) return found;
      }
    }
    resize(w,h) { assert(w>0 && h>0); this.width=w; this.height=h; }
    rescale(f) { this.resize(this.width*f,this.height*f); }
    setPluginData(k,v) { assert(Buffer.byteLength(v)<100000); this.tags[k]=v; }
    getPluginData(k) { return this.tags[k] || ''; }
    async loadAsync() {}
    async setFillStyleIdAsync(k) { this.fillStyleId=k; this.fills=styles[k].paints; }
    async setTextStyleIdAsync(k) { assert(styles[k]); this.textStyleId=k; }
    async setEffectStyleIdAsync(k) { assert(!k || styles[k]); this.effectStyleId=k; }
    async setReactionsAsync(r) { assert(nodes[r[0].actions[0].destinationId]); this.reactions=r; }
    addComponentProperty(k,t,v) { this.componentProperties[k+'#1']={type:t,value:v}; return k+'#1'; }
    setProperties(p) {
      for (const [k,v] of Object.entries(p)) {
        const prop=this.componentProperties[k];
        assert(prop,k+' on '+this.name);
        if (prop.type==='VARIANT') {
          const next=this.main.parent.children.find(n => n.name===k+'='+v);
          assert(next);
          const fresh=next.createInstance();
          this.children=[];
          for (const n of fresh.children) this.appendChild(n);
          this.main=next;
        } else {
          const label=this.findOne(n => n.componentPropertyReferences?.characters===k);
          if (label) label.characters=v;
        }
        prop.value=v;
      }
    }
    copy(instancing=false) {
      const n=new Node(this.type);
      const {id,children,parent,tags,componentProperties,...rest}=this;
      Object.assign(n,rest,{tags:{...tags},componentProperties:structuredClone(componentProperties)});
      if (instancing && this.type==='INSTANCE') {
        n.inherited=this;
        delete n.localOpacity;
      }
      for(const c of children) n.appendChild(c.copy(instancing));
      return n;
    }
    async getMainComponentAsync() { return this.main; }
    createInstance() {
      const n=this.copy(true);
      n.type='INSTANCE';
      n.main=this;
      delete n.localOpacity;
      if (this.parent.type==='COMPONENT_SET') {
        const [k,v]=this.name.split('=');
        n.componentProperties=structuredClone(this.parent.componentProperties);
        n.componentProperties[k]={type:'VARIANT',value:v};
      }
      return n;
    }
  }
  const root = new Node('DOCUMENT');
  const figma = {
    root,viewport:{scrollAndZoomIntoView(){}},showUI(){},commitUndo(){},
    ui:{postMessage(m){reply=structuredClone(m);}},
    base64Decode:s=>Buffer.from(s,'base64'),base64Encode:b=>Buffer.from(b).toString('base64'),
    createImage(b) {
      assert(b.length>64);
      const hash=String(b.length);
      images.set(hash,b);
      return {hash};
    },
    getImageByHash:hash=>({getBytesAsync:async()=>images.get(hash)}),
    listAvailableFontsAsync:async()=>[{fontName:{family:'Inter',style:'Bold'}}],
    loadFontAsync:async f=>assert(f.family && f.style),
    setCurrentPageAsync:async p=>{figma.currentPage=p;},
    createPage(){const p=new Node('PAGE');root.appendChild(p);return p;},
    combineAsVariants(a,p){
      const s=new Node('COMPONENT_SET');
      p.appendChild(s);
      for(const n of a) s.appendChild(n);
      return s;
    },
    createNodeFromSvg(svg) {
      const n=new Node('FRAME');
      n.svg=svg;
      n.resize(+svg.match(/width="([\d.]+)"/)[1],+svg.match(/height="([\d.]+)"/)[1]);
      return n;
    }
  };
  for (const type of ['Frame','Component','Rectangle','Text']) figma['create'+type]=()=>new Node(type.toUpperCase());
  for (const kind of ['Paint','Effect','Text']) {
    figma['create'+kind+'Style']=()=>{const s=new Node(kind);styles[s.id]=s;return s;};
    figma['getLocal'+kind+'StylesAsync']=async()=>Object.values(styles).filter(s=>s.type===kind);
  }
  figma.currentPage=figma.createPage();
  vm.runInNewContext(code,{figma,__html__:html,console:{error:e=>{lastError=e;}}},{filename:'code.js'});
  async function run(action,model=null,selection=[],expectedError) {
    lastError=reply=undefined;
    await figma.ui.onmessage({action,model:structuredClone(model),selection});
    if (expectedError) {
      assert.equal(reply.action,'error');
      assert.match(reply.text,expectedError);
    } else {
      if(lastError) throw lastError;
      assert.equal(reply.action,action==='export'?'download':'done');
    }
    return reply;
  }
  return {root,figma,run,styles,nodes};
}
module.exports={fixture,design,html};
