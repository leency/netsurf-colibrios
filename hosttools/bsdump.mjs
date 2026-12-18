import fs from 'fs'; import path from 'path';
const CACHE=path.join(import.meta.dirname,'bscache');
const files=fs.readdirSync(CACHE).filter(f=>f.endsWith('.js')&&f!=='util.js'&&!f.startsWith('features_'));
for(const f of files){
  const mod=await import('file://'+path.join(CACHE,f).split(path.sep).join('/'));
  const s=mod.default; if(!s||s.status!=='stable') continue;
  const id=f.replace(/\.js$/,'');
  for(const [g,d] of Object.entries(s.globals||{})){
    console.log(`G\t${id}\t${g}\textends=${d.extends||''}\tmembers=${(d.members||[]).join(',')}\tmethods=${(d.methods||[]).join(',')}\tprops=${(d.properties||[]).join(',')}`);
  }
  for(const [a,d] of Object.entries(s.atrules||{})){
    console.log(`A\t${id}\t${a}\tprelude=${d.prelude||''}\tcontents=${d.contents??''}\tdescs=${Object.entries(d.descriptors||{}).map(([k,v])=>k+'['+(v.values||(v.value?[v.value]:[])).length+']').join(' ')}`);
  }
  for(const [m,d] of Object.entries(s.mediaqueries||{})) console.log(`M\t${id}\t${m}\t${JSON.stringify(d.tests||'')}`);
  for(const [u,d] of Object.entries(s.units||{})) console.log(`U\t${id}\t${u}\t${JSON.stringify(d)}`);
  for(const [u,d] of Object.entries(s.values||{})) console.log(`V\t${id}\t${u}\t${JSON.stringify(d).slice(0,200)}`);
}
