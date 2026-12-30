// Node is needed only when editing the bundled design or panel.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { join } from 'node:path';

const root = fileURLToPath(new URL('.', import.meta.url));
const read = file => readFileSync(join(root, file), 'utf8').replace(/\r\n/g, '\n');
const parts = ['colors', 'typography', 'effects', 'components', 'screens', 'paths', 'images'];
const [command,input,output] = process.argv.slice(2);
if (command === '--split') {
  if (!input || !output) throw Error('Expected --split <export.json> <new directory>');
  const data = JSON.parse(readFileSync(input,'utf8').replace(/^\uFEFF/,''));
  if (data.schemaVersion !== 1 || !parts.every(k => data[k] && typeof data[k] === 'object')) {
    throw Error('Expected a Menu Studio export, schemaVersion 1.');
  }
  // Only write to a new directory. Review before replacing any tracked source.
  mkdirSync(output);
  for (const part of parts) {
    writeFileSync(join(output,part + '.json'),JSON.stringify(data[part],null,2) + '\n',{flag:'wx'});
  }
  process.exit(0);
}
if (command && command !== '--check') throw Error('Unknown option: ' + command);
const model = { schemaVersion: 1 };
for (const part of parts) {
  model[part] = JSON.parse(read('design/' + part + '.json'));
}
const payload = JSON.stringify(model).replace(/</g, '\\u003c');
const html = '<!doctype html>\n<script type="application/json" id="design">' + payload + '</script>\n' + read('panel.html');
if (command === '--check') {
  if (read('assets.html') !== html) throw Error('Run node figma/build.mjs to refresh assets.html');
} else {
  writeFileSync(join(root, 'assets.html'), html);
}
