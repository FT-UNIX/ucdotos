const rss=()=>Math.round(process.memoryUsage().rss/1048576);
const m=new WebAssembly.Memory({initial:1,maximum:8192}); m.grow(4095);
const u=new Uint8Array(m.buffer); console.log('grown 256MiB rss',rss());
let s=0; for(let i=0;i<u.length;i+=4096) s+=u[i]; console.log('read every 4K page rss',rss(), s);
const a=new Uint8Array(65536); for(let o=0;o<128<<20;o+=65536){ const v=u.subarray(o,o+65536); let nz=false; for(let j=0;j<65536;j+=4){ if(v[j]){nz=true;break;} } if(nz) v.set(a); }
console.log('compare-then-zero 128MiB rss',rss());
u.fill(0,0,128<<20); console.log('plain zero 128MiB rss',rss());
